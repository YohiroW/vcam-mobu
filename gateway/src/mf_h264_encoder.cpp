#include "vcam/mf_h264_encoder.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <codecapi.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mftransform.h>
#include <objbase.h>
#include <windows.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <format>
#include <mutex>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace vcam {
namespace {

std::string toLowerAscii(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return out;
}

std::string wideToUtf8(const wchar_t* wstr) {
  if (wstr == nullptr || *wstr == L'\0') {
    return {};
  }
  const int len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
  if (len <= 1) {
    return {};
  }
  std::string out(static_cast<size_t>(len - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), len, nullptr, nullptr);
  return out;
}

uint32_t inferVendorFromName(std::string_view lowerName) noexcept {
  if (lowerName.find("nvidia") != std::string_view::npos ||
      lowerName.find("nvenc") != std::string_view::npos) {
    return 0x10DEu;
  }
  if (lowerName.find("amd") != std::string_view::npos ||
      lowerName.find("radeon") != std::string_view::npos) {
    return 0x1002u;
  }
  if (lowerName.find("intel") != std::string_view::npos ||
      lowerName.find("qsv") != std::string_view::npos) {
    return 0x8086u;
  }
  return 0u;
}

bool matchesRequestedBackend(EncoderBackend backend, bool isHardware, std::string_view lowerName) {
  switch (backend) {
  case EncoderBackend::Auto:
    return true;
  case EncoderBackend::Nvenc:
    return isHardware && (lowerName.find("nvidia") != std::string_view::npos ||
                          lowerName.find("nvenc") != std::string_view::npos);
  case EncoderBackend::Amf:
    return isHardware && (lowerName.find("amd") != std::string_view::npos ||
                          lowerName.find("radeon") != std::string_view::npos);
  case EncoderBackend::Qsv:
    return isHardware && (lowerName.find("intel") != std::string_view::npos ||
                          lowerName.find("qsv") != std::string_view::npos);
  case EncoderBackend::Software:
    return !isHardware;
  }
  return false;
}

void convertBgraToNv12Cpu(const uint8_t* bgra,
                          uint32_t bgraStride,
                          uint32_t width,
                          uint32_t height,
                          uint8_t* dstY,
                          uint32_t dstYStride,
                          uint8_t* dstUV,
                          uint32_t dstUVStride) noexcept {
  // BT.709 limited-range integer approximation (Y: 16..235, UV: 16..240)
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* row = bgra + static_cast<size_t>(y) * bgraStride;
    uint8_t* yOut = dstY + static_cast<size_t>(y) * dstYStride;
    for (uint32_t x = 0; x < width; ++x) {
      const int b = row[x * 4 + 0];
      const int g = row[x * 4 + 1];
      const int r = row[x * 4 + 2];
      const int luma = ((47 * r + 157 * g + 16 * b + 128) >> 8) + 16;
      yOut[x] = static_cast<uint8_t>(std::clamp(luma, 0, 255));
    }
  }

  for (uint32_t y = 0; y < height; y += 2) {
    const uint8_t* row0 = bgra + static_cast<size_t>(y) * bgraStride;
    const uint8_t* row1 = bgra + static_cast<size_t>(y + 1) * bgraStride;
    uint8_t* uvOut = dstUV + static_cast<size_t>(y / 2) * dstUVStride;
    for (uint32_t x = 0; x < width; x += 2) {
      const int b = (row0[x * 4 + 0] + row0[(x + 1) * 4 + 0] + row1[x * 4 + 0] +
                     row1[(x + 1) * 4 + 0] + 2) >>
                    2;
      const int g = (row0[x * 4 + 1] + row0[(x + 1) * 4 + 1] + row1[x * 4 + 1] +
                     row1[(x + 1) * 4 + 1] + 2) >>
                    2;
      const int r = (row0[x * 4 + 2] + row0[(x + 1) * 4 + 2] + row1[x * 4 + 2] +
                     row1[(x + 1) * 4 + 2] + 2) >>
                    2;
      const int u = ((-26 * r - 86 * g + 112 * b + 128) >> 8) + 128;
      const int v = ((112 * r - 102 * g - 10 * b + 128) >> 8) + 128;
      uvOut[x + 0] = static_cast<uint8_t>(std::clamp(u, 0, 255));
      uvOut[x + 1] = static_cast<uint8_t>(std::clamp(v, 0, 255));
    }
  }
}

bool setCodecUint32(ICodecAPI* api, const GUID& key, uint32_t value) noexcept {
  if (!api) {
    return false;
  }
  VARIANT var{};
  VariantInit(&var);
  var.vt = VT_UI4;
  var.ulVal = value;
  const HRESULT hr = api->SetValue(&key, &var);
  VariantClear(&var);
  return SUCCEEDED(hr);
}

bool setCodecBool(ICodecAPI* api, const GUID& key, bool value) noexcept {
  if (!api) {
    return false;
  }
  VARIANT var{};
  VariantInit(&var);
  var.vt = VT_BOOL;
  var.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
  const HRESULT hr = api->SetValue(&key, &var);
  VariantClear(&var);
  return SUCCEEDED(hr);
}

uint32_t getDeviceVendorId(ID3D11Device* dev) noexcept {
  if (!dev) {
    return 0;
  }
  ComPtr<IDXGIDevice> dxgiDev;
  if (FAILED(dev->QueryInterface(IID_PPV_ARGS(&dxgiDev))) || !dxgiDev) {
    return 0;
  }
  ComPtr<IDXGIAdapter> adapter;
  if (FAILED(dxgiDev->GetAdapter(&adapter)) || !adapter) {
    return 0;
  }
  DXGI_ADAPTER_DESC desc{};
  if (FAILED(adapter->GetDesc(&desc))) {
    return 0;
  }
  return desc.VendorId;
}

ComPtr<ID3D11Device> createDeviceForVendor(uint32_t vendorId,
                                           ComPtr<ID3D11DeviceContext>* outCtx) {
  ComPtr<IDXGIFactory1> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || !factory) {
    return nullptr;
  }
  for (UINT i = 0;; ++i) {
    ComPtr<IDXGIAdapter1> adapter;
    if (factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND) {
      break;
    }
    DXGI_ADAPTER_DESC1 desc{};
    if (FAILED(adapter->GetDesc1(&desc))) {
      continue;
    }
    if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) {
      continue;
    }
    if (vendorId != 0 && desc.VendorId != vendorId) {
      continue;
    }

    constexpr D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    HRESULT hr = D3D11CreateDevice(
        adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, levels, 2,
        D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) {
      hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                             D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2, D3D11_SDK_VERSION,
                             &dev, nullptr, &ctx);
    }
    if (SUCCEEDED(hr) && dev) {
      ComPtr<ID3D10Multithread> mt;
      if (SUCCEEDED(dev.As(&mt)) && mt) {
        mt->SetMultithreadProtected(TRUE);
      }
      if (outCtx) {
        *outCtx = ctx;
      }
      return dev;
    }
  }
  return nullptr;
}

struct MftCandidate {
  ComPtr<IMFActivate> activate;
  std::string friendlyName;
  std::string lowerName;
  bool isHardware{false};
  uint32_t vendorId{0};
};

struct AsyncEventState {
  std::mutex mutex;
  std::condition_variable cv;
  uint32_t needInputCount{0};
  uint32_t haveOutputCount{0};
  bool drainComplete{false};
  bool stopping{false};
  ComPtr<IMFMediaEventGenerator> eventGen;
};

class MftEventCallback final : public IMFAsyncCallback {
public:
  explicit MftEventCallback(std::shared_ptr<AsyncEventState> state)
      : state_(std::move(state)) {}

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) {
      return E_POINTER;
    }
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFAsyncCallback)) {
      *ppv = static_cast<IMFAsyncCallback*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }

  STDMETHODIMP_(ULONG) AddRef() override {
    return static_cast<ULONG>(refCount_.fetch_add(1, std::memory_order_relaxed) + 1);
  }

  STDMETHODIMP_(ULONG) Release() override {
    const ULONG next = static_cast<ULONG>(refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1);
    if (next == 0) {
      delete this;
    }
    return next;
  }

  STDMETHODIMP GetParameters(DWORD* pdwFlags, DWORD* pdwQueue) override {
    if (pdwFlags) {
      *pdwFlags = 0;
    }
    if (pdwQueue) {
      *pdwQueue = MFASYNC_CALLBACK_QUEUE_MULTITHREADED;
    }
    return S_OK;
  }

  STDMETHODIMP Invoke(IMFAsyncResult* pResult) override {
    auto s = state_.lock();
    if (!s) {
      return S_OK;
    }

    ComPtr<IMFMediaEvent> event;
    ComPtr<IMFMediaEventGenerator> gen;
    {
      std::lock_guard lock(s->mutex);
      if (s->stopping || !s->eventGen) {
        return S_OK;
      }
      gen = s->eventGen;
    }

    if (FAILED(gen->EndGetEvent(pResult, &event))) {
      return S_OK;
    }

    if (event) {
      MediaEventType type = MEUnknown;
      if (SUCCEEDED(event->GetType(&type))) {
        std::lock_guard lock(s->mutex);
        if (type == METransformNeedInput) {
          ++s->needInputCount;
          s->cv.notify_all();
        } else if (type == METransformHaveOutput) {
          ++s->haveOutputCount;
          s->cv.notify_all();
        } else if (type == METransformDrainComplete) {
          s->drainComplete = true;
          s->cv.notify_all();
        }
      }
    }

    std::lock_guard lock(s->mutex);
    if (!s->stopping && s->eventGen) {
      s->eventGen->BeginGetEvent(this, nullptr);
    }
    return S_OK;
  }

private:
  ~MftEventCallback() = default;

  std::atomic<long> refCount_{1};
  std::weak_ptr<AsyncEventState> state_;
};

} // namespace

std::optional<EncoderBackend> parseEncoderBackend(std::string_view name) {
  const std::string low = toLowerAscii(name);
  if (low == "auto") {
    return EncoderBackend::Auto;
  }
  if (low == "nvenc" || low == "nvidia") {
    return EncoderBackend::Nvenc;
  }
  if (low == "amf" || low == "amd") {
    return EncoderBackend::Amf;
  }
  if (low == "qsv" || low == "intel") {
    return EncoderBackend::Qsv;
  }
  if (low == "sw" || low == "software") {
    return EncoderBackend::Software;
  }
  return std::nullopt;
}

std::string_view encoderBackendName(EncoderBackend b) noexcept {
  switch (b) {
  case EncoderBackend::Auto:
    return "auto";
  case EncoderBackend::Nvenc:
    return "nvenc";
  case EncoderBackend::Amf:
    return "amf";
  case EncoderBackend::Qsv:
    return "qsv";
  case EncoderBackend::Software:
    return "sw";
  }
  return "auto";
}

std::vector<AnnexBNalUnit> parseAnnexBNalus(std::span<const uint8_t> bitstream) {
  std::vector<AnnexBNalUnit> out;
  const size_t n = bitstream.size();

  auto findStartCode = [&](size_t from, size_t& scLen) -> size_t {
    for (size_t pos = from; pos + 2 < n; ++pos) {
      if (bitstream[pos] == 0x00 && bitstream[pos + 1] == 0x00) {
        if (bitstream[pos + 2] == 0x01) {
          scLen = 3;
          return pos;
        }
        if (pos + 3 < n && bitstream[pos + 2] == 0x00 && bitstream[pos + 3] == 0x01) {
          scLen = 4;
          return pos;
        }
      }
    }
    return n;
  };

  size_t scLen = 0;
  size_t cur = findStartCode(0, scLen);
  while (cur < n) {
    const size_t nalStart = cur + scLen;
    size_t nextScLen = 0;
    const size_t next = findStartCode(nalStart, nextScLen);
    if (nalStart < next) {
      const uint8_t nalType = bitstream[nalStart] & 0x1Fu;
      out.push_back(AnnexBNalUnit{
          .startCodeOffset = cur,
          .nalOffset = nalStart,
          .nalSize = next - nalStart,
          .nalType = nalType,
      });
    }
    cur = next;
    scLen = nextScLen;
  }
  return out;
}

struct MfH264Encoder::Impl {
  bool comInitialized{false};
  bool mfStarted{false};

  EncoderConfig config{};
  ID3D11Device* externalDevice{nullptr};

  // Active encoding device (either externalDevice or dedicated adapter device)
  ComPtr<ID3D11Device> encDevice;
  ComPtr<ID3D11DeviceContext> encContext;
  bool encDeviceMatchesExternal{false};
  ComPtr<IMFDXGIDeviceManager> dxgiManager;
  UINT dxgiResetToken{0};
  bool useDxgiSamples{false};

  // GPU BGRA -> NV12 VideoProcessor (when externalDevice == encDevice)
  ComPtr<ID3D11VideoDevice> videoDevice;
  ComPtr<ID3D11VideoContext> videoContext;
  ComPtr<ID3D11VideoProcessorEnumerator> vpEnum;
  ComPtr<ID3D11VideoProcessor> videoProcessor;

  // 4-slot NV12 texture ring for GPU encoding + staging fallback
  static constexpr size_t kNv12RingSize = 4;
  std::array<ComPtr<ID3D11Texture2D>, kNv12RingSize> nv12Textures;
  std::array<ComPtr<ID3D11VideoProcessorOutputView>, kNv12RingSize> nv12OutputViews;
  ComPtr<ID3D11Texture2D> nv12Staging;
  size_t nv12RingCursor{0};

  // CPU scratch buffer when converting BGRA -> NV12 on CPU
  std::vector<uint8_t> cpuNv12Scratch;
  ComPtr<ID3D11Texture2D> readbackStaging;
  uint64_t textureReadbacks{};
  std::vector<uint8_t> readbackPixels, resizedPixels;

  // Active Media Foundation MFT
  ComPtr<IMFTransform> transform;
  ComPtr<ICodecAPI> codecApi;
  MFT_OUTPUT_STREAM_INFO outStreamInfo{};
  bool mftProvidesSamples{false};
  bool isHardware{false};
  bool isAsync{false};
  std::string selectedName;
  std::string lastError;

  // Async event bridge
  std::shared_ptr<AsyncEventState> asyncState;
  ComPtr<MftEventCallback> asyncCallback;

  // Cached H.264 parameter sets (raw NAL payloads without Annex-B start codes)
  std::vector<uint8_t> cachedSps;
  std::vector<uint8_t> cachedPps;
  bool forceNextIdr{true};

  Impl() {
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(comHr)) {
      comInitialized = true;
    }
    if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET))) {
      mfStarted = true;
    }
  }

  ~Impl() {
    shutdown();
    if (mfStarted) {
      MFShutdown();
      mfStarted = false;
    }
    if (comInitialized) {
      CoUninitialize();
      comInitialized = false;
    }
  }

  void shutdown() {
    if (asyncState) {
      {
        std::lock_guard lock(asyncState->mutex);
        asyncState->stopping = true;
        asyncState->eventGen.Reset();
        asyncState->cv.notify_all();
      }
      if (transform) {
        transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        transform->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        ComPtr<IMFShutdown> mfShutdown;
        if (SUCCEEDED(transform.As(&mfShutdown)) && mfShutdown) {
          mfShutdown->Shutdown();
        }
      }
      asyncCallback.Reset();
      asyncState.reset();
    } else if (transform) {
      transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
      transform->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    }

    codecApi.Reset();
    transform.Reset();
    dxgiManager.Reset();
    for (auto& v : nv12OutputViews) {
      v.Reset();
    }
    for (auto& t : nv12Textures) {
      t.Reset();
    }
    nv12Staging.Reset();
    readbackStaging.Reset();
    textureReadbacks = 0;
    videoProcessor.Reset();
    vpEnum.Reset();
    videoContext.Reset();
    videoDevice.Reset();
    encContext.Reset();
    encDevice.Reset();
    cachedSps.clear();
    cachedPps.clear();
    useDxgiSamples = false;
    encDeviceMatchesExternal = false;
  }

  std::vector<MftCandidate> enumerateCandidates(uint32_t externalVendorId) {
    MFT_REGISTER_TYPE_INFO outType{MFMediaType_Video, MFVideoFormat_H264};
    std::vector<MftCandidate> all;

    auto collect = [&](UINT32 flags, bool hw) {
      IMFActivate** activates = nullptr;
      UINT32 count = 0;
      if (FAILED(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, flags, nullptr, &outType, &activates,
                           &count)) ||
          activates == nullptr) {
        return;
      }
      for (UINT32 i = 0; i < count; ++i) {
        ComPtr<IMFActivate> act;
        act.Attach(activates[i]);
        if (!act) {
          continue;
        }
        wchar_t* wname = nullptr;
        UINT32 wlen = 0;
        std::string name = hw ? "Hardware H.264 MFT" : "Software H.264 MFT";
        if (SUCCEEDED(act->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &wname, &wlen)) &&
            wname != nullptr) {
          name = wideToUtf8(wname);
          CoTaskMemFree(wname);
        }
        const std::string low = toLowerAscii(name);
        if (matchesRequestedBackend(config.backend, hw, low)) {
          all.push_back(MftCandidate{
              .activate = act,
              .friendlyName = std::move(name),
              .lowerName = std::move(low),
              .isHardware = hw,
              .vendorId = inferVendorFromName(low),
          });
        }
      }
      CoTaskMemFree(activates);
    };

    if (config.backend != EncoderBackend::Software) {
      collect(MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, true);
    }
    if (config.backend == EncoderBackend::Auto || config.backend == EncoderBackend::Software) {
      collect(MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER, false);
    }

    if (config.backend == EncoderBackend::Auto) {
      std::stable_sort(all.begin(), all.end(),
                       [externalVendorId](const MftCandidate& a, const MftCandidate& b) {
                         auto rank = [externalVendorId](const MftCandidate& c) -> int {
                           if (c.isHardware && externalVendorId != 0 &&
                               c.vendorId == externalVendorId) {
                             return 0;
                           }
                           if (c.isHardware) {
                             return 1;
                           }
                           return 2;
                         };
                         return rank(a) < rank(b);
                       });
    }
    return all;
  }

  bool setupDxgiResources(const MftCandidate& candidate) {
    useDxgiSamples = false;
    encDeviceMatchesExternal = false;

    if (!candidate.isHardware) {
      return true; // Software MFT uses CPU NV12 buffers cleanly
    }

    const uint32_t extVendor = getDeviceVendorId(externalDevice);
    if (externalDevice != nullptr &&
        (candidate.vendorId == 0 || candidate.vendorId == extVendor)) {
      encDevice = externalDevice;
      externalDevice->GetImmediateContext(&encContext);
      encDeviceMatchesExternal = true;
    } else if (candidate.vendorId != 0) {
      encDevice = createDeviceForVendor(candidate.vendorId, &encContext);
    }

    if (!encDevice || !encContext) {
      return true; // Fall back to CPU NV12 buffers
    }

    if (FAILED(MFCreateDXGIDeviceManager(&dxgiResetToken, &dxgiManager)) || !dxgiManager) {
      encDevice.Reset();
      encContext.Reset();
      return true;
    }

    if (FAILED(dxgiManager->ResetDevice(encDevice.Get(), dxgiResetToken))) {
      dxgiManager.Reset();
      encDevice.Reset();
      encContext.Reset();
      return true;
    }

    const HRESULT setMgrHr = transform->ProcessMessage(
        MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(dxgiManager.Get()));
    if (FAILED(setMgrHr)) {
      dxgiManager.Reset();
      encDevice.Reset();
      encContext.Reset();
      return true; // Clean fallback to CPU NV12 path
    }

    // Allocate NV12 GPU texture ring (try RenderTarget first so VideoProcessorBlt works)
    D3D11_TEXTURE2D_DESC nv12Desc{};
    nv12Desc.Width = config.width;
    nv12Desc.Height = config.height;
    nv12Desc.MipLevels = 1;
    nv12Desc.ArraySize = 1;
    nv12Desc.Format = DXGI_FORMAT_NV12;
    nv12Desc.SampleDesc.Count = 1;
    nv12Desc.Usage = D3D11_USAGE_DEFAULT;
    nv12Desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    bool createdRing = true;
    for (size_t i = 0; i < kNv12RingSize; ++i) {
      if (FAILED(encDevice->CreateTexture2D(&nv12Desc, nullptr, &nv12Textures[i]))) {
        nv12Desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(encDevice->CreateTexture2D(&nv12Desc, nullptr, &nv12Textures[i]))) {
          nv12Desc.BindFlags = 0;
          if (FAILED(encDevice->CreateTexture2D(&nv12Desc, nullptr, &nv12Textures[i]))) {
            createdRing = false;
            break;
          }
        }
      }
    }

    if (!createdRing) {
      dxgiManager.Reset();
      transform->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
      return true;
    }

    // Try setting up GPU VideoProcessor if encDevice == externalDevice and BindFlags supports RT
    if (encDeviceMatchesExternal && (nv12Desc.BindFlags & D3D11_BIND_RENDER_TARGET) != 0) {
      if (SUCCEEDED(encDevice.As(&videoDevice)) && SUCCEEDED(encContext.As(&videoContext)) &&
          videoDevice && videoContext) {
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC contentDesc{};
        contentDesc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        contentDesc.InputWidth = config.width;
        contentDesc.InputHeight = config.height;
        contentDesc.OutputWidth = config.width;
        contentDesc.OutputHeight = config.height;
        contentDesc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

        if (SUCCEEDED(videoDevice->CreateVideoProcessorEnumerator(&contentDesc, &vpEnum)) &&
            SUCCEEDED(videoDevice->CreateVideoProcessor(vpEnum.Get(), 0, &videoProcessor))) {
          bool viewsOk = true;
          for (size_t i = 0; i < kNv12RingSize; ++i) {
            D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC vpovDesc{};
            vpovDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
            if (FAILED(videoDevice->CreateVideoProcessorOutputView(
                    nv12Textures[i].Get(), vpEnum.Get(), &vpovDesc, &nv12OutputViews[i]))) {
              viewsOk = false;
              break;
            }
          }
          if (!viewsOk) {
            for (auto& v : nv12OutputViews) {
              v.Reset();
            }
            videoProcessor.Reset();
            vpEnum.Reset();
          }
        }
      }
    }

    // Always create staging NV12 texture for CPU-to-GPU upload fallback (e.g. cross-GPU AMF)
    D3D11_TEXTURE2D_DESC stDesc = nv12Desc;
    stDesc.Usage = D3D11_USAGE_STAGING;
    stDesc.BindFlags = 0;
    stDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(encDevice->CreateTexture2D(&stDesc, nullptr, &nv12Staging)) && !videoProcessor) {
      dxgiManager.Reset();
      transform->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
      return true;
    }

    useDxgiSamples = true;
    return true;
  }

  bool configureMediaTypes() {
    auto trySetOut = [&](bool withProfile) -> HRESULT {
      ComPtr<IMFMediaType> outType;
      HRESULT hr = MFCreateMediaType(&outType);
      if (FAILED(hr)) {
        return hr;
      }
      outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
      outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
      outType->SetUINT32(MF_MT_AVG_BITRATE, config.bitrateBps);
      outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
      MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, config.width, config.height);
      MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, config.fps, 1);
      MFSetAttributeRatio(outType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
      if (withProfile) {
        outType->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Base);
      }
      return transform->SetOutputType(0, outType.Get(), 0);
    };

    HRESULT hr = trySetOut(true);
    if (FAILED(hr)) {
      hr = trySetOut(false);
    }
    if (FAILED(hr)) {
      for (DWORD idx = 0;; ++idx) {
        ComPtr<IMFMediaType> avail;
        if (transform->GetOutputAvailableType(0, idx, &avail) != S_OK) {
          break;
        }
        GUID sub{};
        if (SUCCEEDED(avail->GetGUID(MF_MT_SUBTYPE, &sub)) && sub == MFVideoFormat_H264) {
          avail->SetUINT32(MF_MT_AVG_BITRATE, config.bitrateBps);
          avail->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
          MFSetAttributeSize(avail.Get(), MF_MT_FRAME_SIZE, config.width, config.height);
          MFSetAttributeRatio(avail.Get(), MF_MT_FRAME_RATE, config.fps, 1);
          MFSetAttributeRatio(avail.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
          hr = transform->SetOutputType(0, avail.Get(), 0);
          if (SUCCEEDED(hr)) {
            break;
          }
        }
      }
    }
    if (FAILED(hr)) {
      lastError = std::format("SetOutputType(H264) failed: 0x{:08X}", static_cast<uint32_t>(hr));
      return false;
    }

    auto configureInput = [&](IMFMediaType* mt) {
      mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
      mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
      mt->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
      MFSetAttributeSize(mt, MF_MT_FRAME_SIZE, config.width, config.height);
      MFSetAttributeRatio(mt, MF_MT_FRAME_RATE, config.fps, 1);
      MFSetAttributeRatio(mt, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    };

    HRESULT inHr = E_FAIL;
    for (DWORD idx = 0;; ++idx) {
      ComPtr<IMFMediaType> avail;
      if (transform->GetInputAvailableType(0, idx, &avail) != S_OK) {
        break;
      }
      GUID sub{};
      if (SUCCEEDED(avail->GetGUID(MF_MT_SUBTYPE, &sub)) && sub == MFVideoFormat_NV12) {
        configureInput(avail.Get());
        inHr = transform->SetInputType(0, avail.Get(), 0);
        if (SUCCEEDED(inHr)) {
          break;
        }
      }
    }
    if (FAILED(inHr)) {
      ComPtr<IMFMediaType> inType;
      if (SUCCEEDED(MFCreateMediaType(&inType))) {
        configureInput(inType.Get());
        inHr = transform->SetInputType(0, inType.Get(), 0);
      }
    }
    if (FAILED(inHr)) {
      lastError = std::format("SetInputType(NV12) failed: 0x{:08X}", static_cast<uint32_t>(inHr));
      return false;
    }

    return true;
  }

  void extractSequenceHeaderFromOutputType() {
    ComPtr<IMFMediaType> curOut;
    if (FAILED(transform->GetOutputCurrentType(0, &curOut)) || !curOut) {
      return;
    }
    UINT32 blobLen = 0;
    if (FAILED(curOut->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &blobLen)) || blobLen == 0) {
      return;
    }
    std::vector<uint8_t> blob(blobLen);
    if (SUCCEEDED(curOut->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, blob.data(), blobLen, &blobLen))) {
      cacheSpsPpsFromBitstream(blob);
    }
  }

  void cacheSpsPpsFromBitstream(std::span<const uint8_t> data) {
    const auto nalus = parseAnnexBNalus(data);
    for (const auto& nal : nalus) {
      if (nal.nalType == 7) {
        cachedSps.assign(data.begin() + nal.nalOffset,
                         data.begin() + nal.nalOffset + nal.nalSize);
      } else if (nal.nalType == 8) {
        cachedPps.assign(data.begin() + nal.nalOffset,
                         data.begin() + nal.nalOffset + nal.nalSize);
      }
    }
  }

  bool tryActivateCandidate(const MftCandidate& cand) {
    shutdown();

    ComPtr<IMFTransform> mft;
    HRESULT hr = cand.activate->ActivateObject(IID_PPV_ARGS(&mft));
    if (FAILED(hr) || !mft) {
      lastError = std::format("ActivateObject({}) failed: 0x{:08X}", cand.friendlyName,
                              static_cast<uint32_t>(hr));
      return false;
    }
    transform = mft;
    selectedName = cand.friendlyName;
    isHardware = cand.isHardware;
    isAsync = false;

    ComPtr<IMFAttributes> attrs;
    if (SUCCEEDED(transform->GetAttributes(&attrs)) && attrs) {
      UINT32 asyncFlag = 0;
      if (SUCCEEDED(attrs->GetUINT32(MF_TRANSFORM_ASYNC, &asyncFlag)) && asyncFlag != 0) {
        isAsync = true;
        if (FAILED(attrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE))) {
          lastError = "Failed to unlock async MFT";
          return false;
        }
      }
    }

    setupDxgiResources(cand);
    if (!configureMediaTypes()) {
      return false;
    }

    if (SUCCEEDED(transform.As(&codecApi)) && codecApi) {
      setCodecBool(codecApi.Get(), CODECAPI_AVLowLatencyMode, true);
      setCodecUint32(codecApi.Get(), CODECAPI_AVEncCommonRateControlMode,
                     eAVEncCommonRateControlMode_CBR);
      setCodecUint32(codecApi.Get(), CODECAPI_AVEncCommonMeanBitRate, config.bitrateBps);
      setCodecUint32(codecApi.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 0);
      setCodecUint32(codecApi.Get(), CODECAPI_AVEncMPVGOPSize, config.fps);
    }

    if (FAILED(transform->GetOutputStreamInfo(0, &outStreamInfo))) {
      lastError = "GetOutputStreamInfo failed";
      return false;
    }
    mftProvidesSamples = (outStreamInfo.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0;

    if (isAsync) {
      ComPtr<IMFMediaEventGenerator> eventGen;
      if (FAILED(transform.As(&eventGen)) || !eventGen) {
        lastError = "Async MFT missing IMFMediaEventGenerator";
        return false;
      }
      asyncState = std::make_shared<AsyncEventState>();
      asyncState->eventGen = eventGen;
      asyncCallback.Attach(new MftEventCallback(asyncState));
      if (FAILED(eventGen->BeginGetEvent(asyncCallback.Get(), nullptr))) {
        lastError = "BeginGetEvent failed";
        return false;
      }
    }

    hr = transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    if (FAILED(hr)) {
      lastError = std::format("NOTIFY_BEGIN_STREAMING failed: 0x{:08X}", static_cast<uint32_t>(hr));
      return false;
    }
    hr = transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    if (FAILED(hr)) {
      lastError = std::format("NOTIFY_START_OF_STREAM failed: 0x{:08X}", static_cast<uint32_t>(hr));
      return false;
    }

    extractSequenceHeaderFromOutputType();
    forceNextIdr = true;
    return true;
  }

  // Software and cross-adapter encoders need addressable BGRA even when the
  // producer supplied only a GPU texture. Reuse staging across equal-size frames.
  bool prepareCpuPixels(BgraFrame& frame) {
    if (!frame.width || !frame.height) {
      return false;
    }
    if (!frame.cpuBgraData) {
      if (!externalDevice || !frame.gpuTexture) {
        return false;
      }
      D3D11_TEXTURE2D_DESC desc{};
      if (readbackStaging) {
        readbackStaging->GetDesc(&desc);
      }
      if (!readbackStaging || desc.Width != frame.width || desc.Height != frame.height) {
        frame.gpuTexture->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = desc.MiscFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(externalDevice->CreateTexture2D(&desc, nullptr, readbackStaging.ReleaseAndGetAddressOf()))) {
          return false;
        }
      }
      ComPtr<ID3D11DeviceContext> context;
      externalDevice->GetImmediateContext(&context);
      context->CopyResource(readbackStaging.Get(), frame.gpuTexture.Get());
      ++textureReadbacks;
      D3D11_MAPPED_SUBRESOURCE mapped{};
      if (FAILED(context->Map(readbackStaging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        return false;
      }
      frame.cpuStrideBytes = mapped.RowPitch;
      readbackPixels.resize(static_cast<size_t>(frame.height) * mapped.RowPitch);
      std::memcpy(readbackPixels.data(), mapped.pData, readbackPixels.size());
      context->Unmap(readbackStaging.Get(), 0);
      frame.cpuBgraData = readbackPixels.data();
    }
    if (frame.width != config.width || frame.height != config.height) {
      resizedPixels.resize(static_cast<size_t>(config.width) * config.height * 4);
      for (uint32_t y = 0; y < config.height; ++y) {
        const size_t srcY = static_cast<size_t>(y) * frame.height / config.height;
        auto* dst = resizedPixels.data() + static_cast<size_t>(y) * config.width * 4;
        const auto* src = frame.cpuBgraData + srcY * frame.cpuStrideBytes;
        for (uint32_t x = 0; x < config.width; ++x) {
          const size_t srcX = static_cast<size_t>(x) * frame.width / config.width;
          std::memcpy(dst + x * 4, src + srcX * 4, 4);
        }
      }
      frame.cpuBgraData = resizedPixels.data();
      frame.cpuStrideBytes = config.width * 4;
    }
    return true;
  }

  ComPtr<IMFSample> buildInputSample(BgraFrame frame, int64_t timestampHns) {
    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample)) || !sample) {
      return nullptr;
    }
    sample->SetSampleTime(timestampHns);
    sample->SetSampleDuration(10'000'000LL / std::max<uint32_t>(config.fps, 1u));

    if (useDxgiSamples) {
      const size_t slot = (nv12RingCursor++) % kNv12RingSize;
      ID3D11Texture2D* dstNv12 = nv12Textures[slot].Get();
      bool converted = false;

      if (videoProcessor && nv12OutputViews[slot] && encDeviceMatchesExternal && frame.gpuTexture &&
          frame.width == config.width && frame.height == config.height) {
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC vpivDesc{};
        vpivDesc.FourCC = 0;
        vpivDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        ComPtr<ID3D11VideoProcessorInputView> inView;
        if (SUCCEEDED(videoDevice->CreateVideoProcessorInputView(
                frame.gpuTexture.Get(), vpEnum.Get(), &vpivDesc, &inView)) &&
            inView) {
          D3D11_VIDEO_PROCESSOR_STREAM stream{};
          stream.Enable = TRUE;
          stream.pInputSurface = inView.Get();
          if (SUCCEEDED(videoContext->VideoProcessorBlt(videoProcessor.Get(),
                                                      nv12OutputViews[slot].Get(), 0, 1, &stream))) {
            encContext->Flush();
            converted = true;
          }
        }
      }

      if (!converted && nv12Staging && prepareCpuPixels(frame)) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(encContext->Map(nv12Staging.Get(), 0, D3D11_MAP_WRITE, 0, &mapped))) {
          auto* dstY = static_cast<uint8_t*>(mapped.pData);
          auto* dstUV = dstY + static_cast<size_t>(config.height) * mapped.RowPitch;
          convertBgraToNv12Cpu(frame.cpuBgraData, frame.cpuStrideBytes, config.width, config.height,
                               dstY, mapped.RowPitch, dstUV, mapped.RowPitch);
          encContext->Unmap(nv12Staging.Get(), 0);
          encContext->CopyResource(dstNv12, nv12Staging.Get());
          encContext->Flush();
          converted = true;
        }
      }

      if (converted) {
        ComPtr<IMFMediaBuffer> buf;
        if (SUCCEEDED(MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), dstNv12, 0, FALSE,
                                                &buf)) &&
            buf) {
          ComPtr<IMF2DBuffer> buf2d;
          DWORD len = config.width * config.height * 3 / 2;
          if (SUCCEEDED(buf.As(&buf2d)) && buf2d) {
            buf2d->GetContiguousLength(&len);
          }
          buf->SetCurrentLength(len);
          sample->AddBuffer(buf.Get());
          return sample;
        }
      }
      return nullptr;
    }

    // Pure CPU NV12 IMFMediaBuffer path (Software MFT or non-DXGI fallback)
    if ((frame.cpuBgraData || frame.gpuTexture) && !prepareCpuPixels(frame)) {
      return nullptr;
    }
    const uint32_t nv12Bytes = config.width * config.height * 3 / 2;
    ComPtr<IMFMediaBuffer> buf;
    if (FAILED(MFCreateMemoryBuffer(nv12Bytes, &buf)) || !buf) {
      return nullptr;
    }
    BYTE* dst = nullptr;
    if (FAILED(buf->Lock(&dst, nullptr, nullptr)) || !dst) {
      return nullptr;
    }
    if (frame.cpuBgraData != nullptr) {
      convertBgraToNv12Cpu(frame.cpuBgraData, frame.cpuStrideBytes, config.width, config.height,
                           dst, config.width, dst + static_cast<size_t>(config.width) * config.height,
                           config.width);
    } else {
      std::memset(dst, 16, static_cast<size_t>(config.width) * config.height);
      std::memset(dst + static_cast<size_t>(config.width) * config.height, 128,
                  static_cast<size_t>(config.width) * config.height / 2);
    }
    buf->Unlock();
    buf->SetCurrentLength(nv12Bytes);
    sample->AddBuffer(buf.Get());
    return sample;
  }

  std::optional<EncodedAccessUnit> pullOneOutputSample(HRESULT& outHr) {
    MFT_OUTPUT_DATA_BUFFER outBuf{};
    ComPtr<IMFSample> allocatedSample;
    if (!mftProvidesSamples) {
      if (FAILED(MFCreateSample(&allocatedSample)) || !allocatedSample) {
        outHr = E_OUTOFMEMORY;
        return std::nullopt;
      }
      ComPtr<IMFMediaBuffer> outMem;
      const DWORD cap = std::max<DWORD>(outStreamInfo.cbSize, 2u * 1024u * 1024u);
      if (FAILED(MFCreateMemoryBuffer(cap, &outMem)) || !outMem) {
        outHr = E_OUTOFMEMORY;
        return std::nullopt;
      }
      allocatedSample->AddBuffer(outMem.Get());
      outBuf.pSample = allocatedSample.Get();
    }

    DWORD status = 0;
    outHr = transform->ProcessOutput(0, 1, &outBuf, &status);
    if (outBuf.pEvents) {
      outBuf.pEvents->Release();
      outBuf.pEvents = nullptr;
    }
    if (FAILED(outHr)) {
      return std::nullopt;
    }

    ComPtr<IMFSample> produced;
    if (mftProvidesSamples) {
      produced.Attach(outBuf.pSample);
    } else {
      produced = allocatedSample;
    }
    if (!produced) {
      return std::nullopt;
    }

    ComPtr<IMFMediaBuffer> contig;
    if (FAILED(produced->ConvertToContiguousBuffer(&contig)) || !contig) {
      return std::nullopt;
    }

    BYTE* ptr = nullptr;
    DWORD len = 0;
    if (FAILED(contig->Lock(&ptr, nullptr, &len)) || !ptr || len == 0) {
      return std::nullopt;
    }

    EncodedAccessUnit au{};
    au.annexBData.assign(ptr, ptr + len);
    contig->Unlock();

    LONGLONG sampleTimeHns = 0;
    if (SUCCEEDED(produced->GetSampleTime(&sampleTimeHns))) {
      au.ptsUs = sampleTimeHns / 10;
    }

    UINT32 cleanPoint = 0;
    produced->GetUINT32(MFSampleExtension_CleanPoint, &cleanPoint);
    cacheSpsPpsFromBitstream(au.annexBData);

    const auto nalus = parseAnnexBNalus(au.annexBData);
    bool hasSps = false;
    bool hasPps = false;
    bool hasIdr = false;
    for (const auto& nal : nalus) {
      if (nal.nalType == 7) {
        hasSps = true;
      } else if (nal.nalType == 8) {
        hasPps = true;
      } else if (nal.nalType == 5) {
        hasIdr = true;
      }
    }
    au.isKeyFrame = hasIdr || (cleanPoint != 0);

    if (au.isKeyFrame && (!hasSps || !hasPps) && !cachedSps.empty() && !cachedPps.empty()) {
      std::vector<uint8_t> prefixed;
      prefixed.reserve(8 + cachedSps.size() + cachedPps.size() + au.annexBData.size());
      static constexpr uint8_t kStartCode[4] = {0x00, 0x00, 0x00, 0x01};
      if (!hasSps) {
        prefixed.insert(prefixed.end(), std::begin(kStartCode), std::end(kStartCode));
        prefixed.insert(prefixed.end(), cachedSps.begin(), cachedSps.end());
      }
      if (!hasPps) {
        prefixed.insert(prefixed.end(), std::begin(kStartCode), std::end(kStartCode));
        prefixed.insert(prefixed.end(), cachedPps.begin(), cachedPps.end());
      }
      prefixed.insert(prefixed.end(), au.annexBData.begin(), au.annexBData.end());
      au.annexBData = std::move(prefixed);
    }

    return au;
  }

  std::optional<EncodedAccessUnit> encodeFrame(const BgraFrame& frame,
                                               int64_t timestampHns,
                                               bool forceKeyFrame) {
    if (!transform) {
      return std::nullopt;
    }

    ComPtr<IMFSample> inSample = buildInputSample(frame, timestampHns);
    if (!inSample) {
      return std::nullopt;
    }

    if (forceKeyFrame || forceNextIdr) {
      forceNextIdr = false;
      setCodecUint32(codecApi.Get(), CODECAPI_AVEncVideoForceKeyFrame, 1);
    }

    if (isAsync && asyncState) {
      {
        std::unique_lock lock(asyncState->mutex);
        const bool ok = asyncState->cv.wait_for(lock, std::chrono::milliseconds(200), [&]() {
          return asyncState->needInputCount > 0 || asyncState->stopping;
        });
        if (!ok || asyncState->stopping) {
          return std::nullopt;
        }
        --asyncState->needInputCount;
      }

      const HRESULT inHr = transform->ProcessInput(0, inSample.Get(), 0);
      if (FAILED(inHr)) {
        return std::nullopt;
      }

      std::unique_lock lock(asyncState->mutex);
      const bool gotOut = asyncState->cv.wait_for(lock, std::chrono::milliseconds(80), [&]() {
        return asyncState->haveOutputCount > 0 || asyncState->stopping;
      });
      if (!gotOut || asyncState->stopping || asyncState->haveOutputCount == 0) {
        return std::nullopt;
      }
      --asyncState->haveOutputCount;
      lock.unlock();

      HRESULT outHr = S_OK;
      return pullOneOutputSample(outHr);
    }

    // Synchronous MFT path
    const HRESULT inHr = transform->ProcessInput(0, inSample.Get(), 0);
    if (FAILED(inHr)) {
      return std::nullopt;
    }

    HRESULT outHr = S_OK;
    return pullOneOutputSample(outHr);
  }

  std::vector<EncodedAccessUnit> drain() {
    std::vector<EncodedAccessUnit> units;
    if (!transform) {
      return units;
    }

    transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    transform->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);

    if (isAsync && asyncState) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
      while (std::chrono::steady_clock::now() < deadline) {
        std::unique_lock lock(asyncState->mutex);
        asyncState->cv.wait_until(lock, deadline, [&]() {
          return asyncState->haveOutputCount > 0 || asyncState->drainComplete ||
                 asyncState->stopping;
        });
        while (asyncState->haveOutputCount > 0) {
          --asyncState->haveOutputCount;
          lock.unlock();
          HRESULT outHr = S_OK;
          if (auto au = pullOneOutputSample(outHr); au.has_value()) {
            units.push_back(std::move(*au));
          }
          lock.lock();
        }
        if (asyncState->drainComplete || asyncState->stopping) {
          break;
        }
      }
    } else {
      for (;;) {
        HRESULT outHr = S_OK;
        auto au = pullOneOutputSample(outHr);
        if (au.has_value()) {
          units.push_back(std::move(*au));
          continue;
        }
        if (outHr == MF_E_TRANSFORM_NEED_MORE_INPUT || FAILED(outHr)) {
          break;
        }
      }
    }

    return units;
  }
};

MfH264Encoder::MfH264Encoder() : impl_(std::make_unique<Impl>()) {}
MfH264Encoder::~MfH264Encoder() = default;

bool MfH264Encoder::initialize(const EncoderConfig& config, ID3D11Device* sourceDevice) {
  impl_->config = config;
  impl_->config.width = clampEvenDimension(config.width);
  impl_->config.height = clampEvenDimension(config.height);
  impl_->config.fps = std::clamp(config.fps, 1u, 240u);
  impl_->externalDevice = sourceDevice;

  if (!impl_->mfStarted) {
    impl_->lastError = "MFStartup failed";
    return false;
  }

  const uint32_t extVendor = getDeviceVendorId(sourceDevice);
  const auto candidates = impl_->enumerateCandidates(extVendor);
  if (candidates.empty()) {
    impl_->lastError = std::format("No matching Media Foundation H.264 encoder for backend '{}'",
                                   encoderBackendName(config.backend));
    return false;
  }

  for (const auto& cand : candidates) {
    if (impl_->tryActivateCandidate(cand)) {
      return true;
    }
  }
  return false;
}

bool MfH264Encoder::reconfigure(uint32_t width, uint32_t height, uint32_t fps, uint32_t bitrateBps) {
  EncoderConfig next = impl_->config;
  next.width = clampEvenDimension(width);
  next.height = clampEvenDimension(height);
  next.fps = std::clamp(fps, 1u, 240u);
  next.bitrateBps = bitrateBps;
  if (next.width == impl_->config.width && next.height == impl_->config.height &&
      next.fps == impl_->config.fps && next.bitrateBps == impl_->config.bitrateBps &&
      impl_->transform != nullptr) {
    return true;
  }
  if (!initialize(next, impl_->externalDevice)) {
    impl_->shutdown();
    return false;
  }
  return true;
}

void MfH264Encoder::shutdown() {
  impl_->shutdown();
}

std::optional<EncodedAccessUnit> MfH264Encoder::encodeFrame(const BgraFrame& frame,
                                                            int64_t timestampHns,
                                                            bool forceKeyFrame) {
  return impl_->encodeFrame(frame, timestampHns, forceKeyFrame);
}

std::vector<EncodedAccessUnit> MfH264Encoder::drain() {
  return impl_->drain();
}

const std::string& MfH264Encoder::selectedEncoderName() const noexcept {
  return impl_->selectedName;
}

bool MfH264Encoder::isHardwareAccelerated() const noexcept {
  return impl_->isHardware;
}

bool MfH264Encoder::isAsyncMft() const noexcept {
  return impl_->isAsync;
}

EncoderInputStats MfH264Encoder::inputStats() const noexcept {
  return {impl_->isHardware && impl_->encDeviceMatchesExternal, impl_->textureReadbacks};
}

uint32_t MfH264Encoder::width() const noexcept {
  return impl_->config.width;
}

uint32_t MfH264Encoder::height() const noexcept {
  return impl_->config.height;
}

uint32_t MfH264Encoder::fps() const noexcept {
  return impl_->config.fps;
}

const std::string& MfH264Encoder::lastError() const noexcept {
  return impl_->lastError;
}

} // namespace vcam
