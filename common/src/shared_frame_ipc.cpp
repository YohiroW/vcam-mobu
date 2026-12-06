#include "vcam/shared_frame_ipc.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <dxgi.h>
#include <optional>
#include <vector>

namespace vcam {
using Microsoft::WRL::ComPtr;
static_assert(sizeof(FrameControl) == 216 && offsetof(FrameControl, frameSeq) == 192);
static_assert(std::atomic<uint32_t>::is_always_lock_free && std::atomic<uint64_t>::is_always_lock_free);

namespace {
struct CloseHandleDeleter {
  void operator()(void* h) const { CloseHandle(h); }
};
struct UnmapDeleter {
  void operator()(void* address) const { UnmapViewOfFile(address); }
};
using Handle = std::unique_ptr<void, CloseHandleDeleter>;

struct Mapping {
  Handle handle;
  std::unique_ptr<void, UnmapDeleter> view;
  size_t mappedBytes{};
  bool create(const std::string& name, size_t size, bool* existing = nullptr) {
    handle.reset(CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                    static_cast<DWORD>(size >> 32), static_cast<DWORD>(size), name.c_str()));
    const bool alreadyExists = GetLastError() == ERROR_ALREADY_EXISTS;
    if (!handle || (alreadyExists && !existing)) {
      return false;
    }
    if (existing) {
      *existing = alreadyExists;
    }
    view.reset(MapViewOfFile(handle.get(), FILE_MAP_WRITE, 0, 0, size));
    return view != nullptr;
  }
  bool open(const char* name, size_t size) {
    handle.reset(OpenFileMappingA(FILE_MAP_READ, FALSE, name));
    if (!handle) {
      return false;
    }
    view.reset(MapViewOfFile(handle.get(), FILE_MAP_READ, 0, 0, size));
    mappedBytes = view ? size : 0;
    return view != nullptr;
  }
};

// The named mutex covers metadata, pixel copies and GPU completion. Readers
// never wait for a producer-held mutex. A crashed producer releases it via Win32.
class FrameLock {
public:
  FrameLock(HANDLE mutex, DWORD timeout) : mutex_(mutex), result_(WaitForSingleObject(mutex, timeout)) {}
  ~FrameLock() { unlock(); }
  void unlock() {
    if (locked()) {
      ReleaseMutex(mutex_);
      result_ = WAIT_FAILED;
    }
  }
  bool locked() const { return result_ == WAIT_OBJECT_0 || result_ == WAIT_ABANDONED; }
  bool abandoned() const { return result_ == WAIT_ABANDONED; }
private:
  HANDLE mutex_;
  DWORD result_;
};

bool validSize(uint32_t width, uint32_t height) {
  return width && height && width <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION &&
         height <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
}

bool bgraTexture(const D3D11_TEXTURE2D_DESC& desc) {
  return desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM && desc.ArraySize == 1 &&
         desc.MipLevels == 1 && desc.SampleDesc.Count == 1 && validSize(desc.Width, desc.Height);
}

bool finishCopy(ID3D11DeviceContext* ctx, ID3D11Query* fence) {
  ctx->End(fence);
  ctx->Flush();
  HRESULT hr = S_FALSE;
  while (hr == S_FALSE) {
    hr = ctx->GetData(fence, nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
    if (hr == S_FALSE) {
      SwitchToThread();
    }
  }
  return hr == S_OK;
}

bool createFence(ID3D11Device* device, ComPtr<ID3D11Query>& fence) {
  const D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT, 0};
  return SUCCEEDED(device->CreateQuery(&desc, fence.ReleaseAndGetAddressOf()));
}
} // namespace

struct SharedFrameWriter::Impl {
  std::string name;
  Handle owner, mutex;
  Mapping mapping, pixels;
  FrameControl* ctrl{};
  std::array<ComPtr<ID3D11Texture2D>, 3> slots;
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11Query> fence;

  uint32_t nextGeneration() const {
    // A new named mapping can start at zero even while a reader remembers an
    // abandoned ring from this process. Existing mappings may come from another PID.
    static std::atomic<uint32_t> last{};
    auto previous = last.load(std::memory_order_relaxed);
    uint32_t next;
    do {
      next = std::max(previous, ctrl->generation) + 1;
      if (next == 0) {
        next = 1;
      }
    } while (!last.compare_exchange_weak(previous, next, std::memory_order_relaxed));
    return next;
  }
  void configure(uint32_t generation, FrameTransport kind, uint32_t width, uint32_t height, uint32_t count) {
    ctrl->generation = generation;
    ctrl->transportKind = kind;
    ctrl->width = width;
    ctrl->height = height;
    ctrl->strideBytes = width * 4;
    ctrl->slotCount = count;
    ctrl->activeSlot = count - 1;
    ctrl->frameSeq = 0;
    ctrl->lastPublishTickMs = 0;
    std::ranges::fill(ctrl->dxgiHandles, 0);
    std::ranges::fill(ctrl->pixelShmName, '\0');
  }
  void publish(uint32_t slot, int64_t timestamp) {
    ctrl->activeSlot = slot;
    ctrl->timestampHns = timestamp;
    ctrl->lastPublishTickMs = GetTickCount64();
    ++ctrl->frameSeq;
  }
};

SharedFrameWriter::SharedFrameWriter() = default;
SharedFrameWriter::~SharedFrameWriter() { close(); }
bool SharedFrameWriter::open(const std::string& name) {
  close();
  auto state = std::make_unique<Impl>();
  state->name = name;
  state->owner.reset(CreateEventA(nullptr, TRUE, FALSE, (name + "_Producer").c_str()));
  if (!state->owner || GetLastError() == ERROR_ALREADY_EXISTS) {
    return false;
  }
  state->mutex.reset(CreateMutexA(nullptr, FALSE, (name + "_Mutex").c_str()));
  FrameLock lock(state->mutex.get(), INFINITE);
  bool existing = false;
  if (!lock.locked() || !state->mapping.create(name, sizeof(FrameControl), &existing)) {
    return false;
  }
  auto* ctrl = static_cast<FrameControl*>(state->mapping.view.get());
  uint32_t generation = 0;
  if (existing && ctrl->magic == kFrameMagic && ctrl->version == 1) {
    generation = ctrl->generation;
  }
  state->ctrl = std::construct_at(ctrl);
  ctrl->generation = generation;
  ctrl->producerPid = GetCurrentProcessId();
  impl_ = std::move(state);
  return true;
}

void SharedFrameWriter::close() {
  if (impl_) {
    {
      FrameLock lock(impl_->mutex.get(), INFINITE);
      if (lock.locked()) {
        impl_->ctrl->transportKind = FrameTransport::None;
        impl_->ctrl->producerPid = 0;
      }
    }
    impl_.reset();
  }
}

uint32_t SharedFrameWriter::generation() const {
  return impl_ ? impl_->ctrl->generation : 0;
}

bool SharedFrameWriter::configureDxgi(std::span<ID3D11Texture2D* const> sharedSlots) {
  if (!impl_ || sharedSlots.size() < 2 || sharedSlots.size() > 3) {
    return false;
  }
  std::array<uint64_t, 3> handles{};
  ComPtr<ID3D11Device> device;
  uint32_t width = 0, height = 0;
  for (size_t i = 0; i < sharedSlots.size(); ++i) {
    auto* texture = sharedSlots[i];
    if (!texture) {
      return false;
    }
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    ComPtr<ID3D11Device> slotDevice;
    texture->GetDevice(&slotDevice);
    if (!bgraTexture(desc) || !(desc.MiscFlags & D3D11_RESOURCE_MISC_SHARED) ||
        (i && (desc.Width != width || desc.Height != height || device != slotDevice))) {
      return false;
    }
    device = slotDevice;
    width = desc.Width;
    height = desc.Height;
    ComPtr<IDXGIResource> resource;
    HANDLE handle{};
    if (FAILED(texture->QueryInterface(IID_PPV_ARGS(&resource))) || FAILED(resource->GetSharedHandle(&handle))) {
      return false;
    }
    const auto value = reinterpret_cast<uint64_t>(handle);
    if (!value || std::ranges::find(handles, value) != handles.end()) {
      return false;
    }
    handles[i] = value;
  }
  ComPtr<ID3D11Query> fence;
  if (!createFence(device.Get(), fence)) {
    return false;
  }
  FrameLock lock(impl_->mutex.get(), INFINITE);
  if (!lock.locked()) {
    return false;
  }
  impl_->configure(impl_->nextGeneration(), FrameTransport::DxgiSharedHandle, width, height,
                   static_cast<uint32_t>(sharedSlots.size()));
  std::ranges::copy(handles, impl_->ctrl->dxgiHandles);
  impl_->pixels = {};
  impl_->slots = {};
  std::ranges::copy(sharedSlots, impl_->slots.begin());
  impl_->fence = std::move(fence);
  impl_->device = std::move(device);
  return true;
}

bool SharedFrameWriter::publishDxgi(ID3D11DeviceContext* context, ID3D11Texture2D* source, int64_t timestamp) {
  if (!impl_ || !context || !source || impl_->ctrl->transportKind != FrameTransport::DxgiSharedHandle ||
      context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) {
    return false;
  }
  D3D11_TEXTURE2D_DESC desc{};
  source->GetDesc(&desc);
  ComPtr<ID3D11Device> contextDevice, sourceDevice;
  context->GetDevice(&contextDevice);
  source->GetDevice(&sourceDevice);
  const auto& ctrl = *impl_->ctrl;
  if (!bgraTexture(desc) || desc.Width != ctrl.width || desc.Height != ctrl.height ||
      contextDevice != impl_->device || sourceDevice != impl_->device) {
    return false;
  }
  FrameLock lock(impl_->mutex.get(), INFINITE);
  if (!lock.locked()) {
    return false;
  }
  const uint32_t slot = (ctrl.activeSlot + 1) % ctrl.slotCount;
  context->CopyResource(impl_->slots[slot].Get(), source);
  if (!finishCopy(context, impl_->fence.Get())) {
    return false;
  }
  impl_->publish(slot, timestamp);
  return true;
}

bool SharedFrameWriter::publishBgra(uint32_t width, uint32_t height, uint32_t stride,
                                    std::span<const uint8_t> pixels, int64_t timestamp) {
  if (!impl_ || !validSize(width, height) || stride < width * 4 ||
      pixels.size() < static_cast<size_t>(height - 1) * stride + width * 4) {
    return false;
  }
  FrameLock lock(impl_->mutex.get(), INFINITE);
  if (!lock.locked()) {
    return false;
  }
  auto& ctrl = *impl_->ctrl;
  const size_t slotBytes = static_cast<size_t>(width) * height * 4;
  if (ctrl.transportKind != FrameTransport::ShmBgraRing || ctrl.width != width || ctrl.height != height) {
    std::string prefix = impl_->name + "_PixelShm_";
    if (impl_->name == kDefaultFrameShm) {
      prefix = R"(Local\UnrealVCamMobu_PixelShm_)";
    }
    const auto generation = impl_->nextGeneration();
    const std::string name = prefix + std::to_string(generation);
    Mapping next;
    if (name.size() >= sizeof(ctrl.pixelShmName) || !next.create(name, 2 * slotBytes)) {
      return false;
    }
    impl_->configure(generation, FrameTransport::ShmBgraRing, width, height, 2);
    std::memcpy(ctrl.pixelShmName, name.c_str(), name.size() + 1);
    impl_->pixels = std::move(next);
    impl_->slots = {};
    impl_->device.Reset();
    impl_->fence.Reset();
  }
  const uint32_t slot = (ctrl.activeSlot + 1) % 2;
  auto* dst = static_cast<uint8_t*>(impl_->pixels.view.get()) + slot * slotBytes;
  for (uint32_t row = 0; row < height; ++row) {
    std::memcpy(dst + static_cast<size_t>(row) * ctrl.strideBytes,
                pixels.data() + static_cast<size_t>(row) * stride, ctrl.strideBytes);
  }
  impl_->publish(slot, timestamp);
  return true;
}

struct SharedFrameReader::Impl {
  std::string name;
  Handle mutex;
  Mapping mapping, pixels;
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11Query> fence;
  std::array<ComPtr<ID3D11Texture2D>, 3> slots;
  std::array<bool, 3> cannotOpenSlot{};
  std::vector<uint8_t> cpu;
  BgraFrame frame;
  FrameTransport transport{};
  uint32_t generation{};
  int64_t timestamp{};
  uint64_t lastTick{};
  struct ProducerGeneration {
    uint32_t producerPid, generation;
    bool operator==(const ProducerGeneration&) const = default;
  };
  std::optional<ProducerGeneration> abandonedGeneration;

  void clearFrame() {
    frame = {};
    pixels = {};
    slots = {};
    cannotOpenSlot = {};
    fence.Reset();
    lastTick = 0;
  }

  void detach(FrameLock& lock) {
    clearFrame();
    transport = FrameTransport::None;
    generation = 0;
    timestamp = 0;
    mapping = {};
    lock.unlock();
    mutex.reset();
  }

  FrameStatus copyDxgi(const FrameControl& ctrl, uint32_t slot, ID3D11DeviceContext* context) {
    if (cannotOpenSlot[slot]) {
      return FrameStatus::DxgiUnavailable;
    }
    if (!slots[slot]) {
      auto handle = reinterpret_cast<HANDLE>(ctrl.dxgiHandles[slot]);
      if (FAILED(device->OpenSharedResource(handle, IID_PPV_ARGS(&slots[slot])))) {
        cannotOpenSlot[slot] = true;
        return FrameStatus::DxgiUnavailable;
      }
      D3D11_TEXTURE2D_DESC desc{};
      slots[slot]->GetDesc(&desc);
      if (!bgraTexture(desc) || desc.Width != ctrl.width || desc.Height != ctrl.height) {
        slots[slot].Reset();
        return FrameStatus::Invalid;
      }
    }
    if (!fence && !createFence(device.Get(), fence)) {
      return FrameStatus::DxgiUnavailable;
    }
    context->CopyResource(frame.gpuTexture.Get(), slots[slot].Get());
    if (!finishCopy(context, fence.Get())) {
      return FrameStatus::DxgiUnavailable;
    }
    return FrameStatus::Fresh;
  }

  FrameStatus copyPixels(const FrameControl& ctrl, uint32_t slot, ID3D11DeviceContext* context) {
    const size_t bytes = static_cast<size_t>(ctrl.strideBytes) * ctrl.height;
    if (!pixels.view && (!std::memchr(ctrl.pixelShmName, 0, sizeof(ctrl.pixelShmName)) ||
        !pixels.open(ctrl.pixelShmName, ctrl.slotCount * bytes))) {
      return FrameStatus::Invalid;
    }
    if ((slot + 1) * bytes > pixels.mappedBytes) {
      return FrameStatus::Invalid;
    }
    cpu.resize(bytes);
    const auto* src = static_cast<const uint8_t*>(pixels.view.get()) + slot * bytes;
    std::memcpy(cpu.data(), src, bytes);
    context->UpdateSubresource(frame.gpuTexture.Get(), 0, nullptr, cpu.data(), ctrl.strideBytes, 0);
    frame.cpuBgraData = cpu.data();
    frame.cpuStrideBytes = ctrl.strideBytes;
    return FrameStatus::Fresh;
  }
};

SharedFrameReader::SharedFrameReader(std::string name) : impl_(std::make_unique<Impl>()) {
  impl_->name = std::move(name);
}
SharedFrameReader::~SharedFrameReader() = default;
const BgraFrame& SharedFrameReader::frame() const { return impl_->frame; }
FrameTransport SharedFrameReader::transport() const { return impl_->transport; }
uint32_t SharedFrameReader::generation() const { return impl_->generation; }
int64_t SharedFrameReader::timestampHns() const { return impl_->timestamp; }

FrameStatus SharedFrameReader::poll(ID3D11Device* device, ID3D11DeviceContext* context) {
  auto& s = *impl_;
  if (!device || !context) {
    return FrameStatus::Invalid;
  }
  if (!s.mutex) {
    s.mutex.reset(OpenMutexA(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, (s.name + "_Mutex").c_str()));
    if (!s.mutex) {
      s.abandonedGeneration.reset();
      return FrameStatus::Absent;
    }
  }
  FrameLock lock(s.mutex.get(), 0);
  if (!lock.locked()) {
    if (s.lastTick && GetTickCount64() - s.lastTick <= kStaleFrameMs && s.device.Get() == device) {
      return FrameStatus::Unchanged;
    }
    return FrameStatus::Absent;
  }
  if (!s.mapping.view && !s.mapping.open(s.name.c_str(), sizeof(FrameControl))) {
    return FrameStatus::Absent;
  }
  const auto& ctrl = *static_cast<const FrameControl*>(s.mapping.view.get());
  const Impl::ProducerGeneration generation{ctrl.producerPid, ctrl.generation};
  if (lock.abandoned()) {
    s.abandonedGeneration = generation;
  }
  if (s.abandonedGeneration == generation) {
    s.detach(lock);
    return FrameStatus::Invalid;
  }
  s.abandonedGeneration.reset();
  if (ctrl.magic != kFrameMagic || ctrl.version != 1) {
    return FrameStatus::Invalid;
  }
  const uint64_t seq = ctrl.frameSeq;
  if (ctrl.transportKind == FrameTransport::None) {
    s.detach(lock);
    return FrameStatus::Absent;
  }
  if (seq == 0) {
    s.lastTick = 0;
    return FrameStatus::Absent;
  }
  const uint64_t tick = ctrl.lastPublishTickMs;
  if (GetTickCount64() - tick > kStaleFrameMs) {
    s.detach(lock);
    return FrameStatus::Stale;
  }
  const uint32_t slot = ctrl.activeSlot;
  if (!validSize(ctrl.width, ctrl.height) ||
      (ctrl.transportKind == FrameTransport::ShmBgraRing && ctrl.strideBytes < ctrl.width * 4) ||
      ctrl.slotCount < 2 || ctrl.slotCount > 3 || slot >= ctrl.slotCount) {
    return FrameStatus::Invalid;
  }
  if (s.device.Get() != device || s.generation != ctrl.generation || s.transport != ctrl.transportKind) {
    s.clearFrame();
    s.device = device;
    s.generation = ctrl.generation;
    s.transport = ctrl.transportKind;
  }
  if (s.frame.gpuTexture && (ctrl.width != s.frame.width || ctrl.height != s.frame.height)) {
    return FrameStatus::Invalid;
  }
  if (s.frame.frameIndex == seq) {
    return FrameStatus::Unchanged;
  }
  if (!s.frame.gpuTexture) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = ctrl.width;
    desc.Height = ctrl.height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &s.frame.gpuTexture))) {
      return FrameStatus::Invalid;
    }
    s.frame.width = ctrl.width;
    s.frame.height = ctrl.height;
  }
  FrameStatus status = FrameStatus::Invalid;
  if (s.transport == FrameTransport::DxgiSharedHandle) {
    status = s.copyDxgi(ctrl, slot, context);
  } else if (s.transport == FrameTransport::ShmBgraRing) {
    status = s.copyPixels(ctrl, slot, context);
  }
  if (status == FrameStatus::Fresh) {
    s.frame.frameIndex = seq;
    s.timestamp = ctrl.timestampHns;
    s.lastTick = tick;
  }
  return status;
}

} // namespace vcam
