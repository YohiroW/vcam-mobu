#include "GlFrameBridge.h"
#include "GlApi.h"

#include <array>
#include <utility>
#include <vector>

namespace vcam {
using Microsoft::WRL::ComPtr;
namespace {
struct CaptureState {
  const gl::Api& api;
  GLint draw = gl::integer(gl::drawBinding);
  GLint read = gl::integer(gl::readBinding);
  GLint drawBuffer = gl::integer(GL_DRAW_BUFFER);
  GLint rb = gl::integer(gl::renderbufferBinding);
  GLint pack = gl::integer(gl::packBinding);
  GLint alignment = gl::integer(GL_PACK_ALIGNMENT), rowLength = gl::integer(GL_PACK_ROW_LENGTH);
  GLint skipRows = gl::integer(GL_PACK_SKIP_ROWS), skipPixels = gl::integer(GL_PACK_SKIP_PIXELS);
  GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST), srgb = glIsEnabled(gl::framebufferSrgb);
  GLint sourceReadBuffer{};

  explicit CaptureState(const gl::Api& gl) : api(gl) {
    api.bindFbo(gl::readFramebuffer, draw);
    sourceReadBuffer = gl::integer(GL_READ_BUFFER); // read selection is per framebuffer
    GLenum color = drawBuffer;
    if (color == GL_FRONT_AND_BACK) {
      color = gl::integer(GL_DOUBLEBUFFER) ? GL_BACK : GL_FRONT;
    }
    glReadBuffer(color);
    glDisable(GL_SCISSOR_TEST);
    glDisable(gl::framebufferSrgb);
  }
  ~CaptureState() {
    api.bindFbo(gl::readFramebuffer, draw);
    glReadBuffer(sourceReadBuffer);
    api.bindFbo(gl::readFramebuffer, read);
    api.bindFbo(gl::drawFramebuffer, draw);
    api.bindRb(gl::renderbuffer, rb);
    api.bindBuffer(gl::packBuffer, pack);
    glPixelStorei(GL_PACK_ALIGNMENT, alignment);
    glPixelStorei(GL_PACK_ROW_LENGTH, rowLength);
    glPixelStorei(GL_PACK_SKIP_ROWS, skipRows);
    glPixelStorei(GL_PACK_SKIP_PIXELS, skipPixels);
    if (scissor) {
      glEnable(GL_SCISSOR_TEST);
    }
    if (srgb) {
      glEnable(gl::framebufferSrgb);
    }
  }
};
} // namespace

struct GlFrameBridge::Impl {
  HGLRC owner = wglGetCurrentContext();
  HDC dc = wglGetCurrentDC();
  gl::Api api;
  gl::NvInterop nv;
  // Modeless device teardown can run on the UI thread while the renderer keeps
  // its own context current. Retained renderbuffers and PBOs share this context.
  HGLRC cleanup{};
  Impl() {
    auto create = gl::proc<HGLRC (WINAPI*)(HDC, HGLRC, const int*)>("wglCreateContextAttribsARB");
    if (create) {
      cleanup = create(dc, owner, nullptr);
    } else {
      cleanup = wglCreateContext(dc);
      if (cleanup && !wglShareLists(owner, cleanup)) {
        wglDeleteContext(cleanup);
        cleanup = nullptr;
      }
    }
  }
  ~Impl() {
    if (cleanup) {
      wglDeleteContext(cleanup);
    }
  }
  int width{}, height{};
  GlTransport preference{};
  FrameTransport path{};
  gl::Target resolve, readback;
  std::array<GLuint, 2> pbos{};
  unsigned nextPbo{};
  bool pending{};
  int64_t previousTime{};
  std::vector<uint8_t> pixels;
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  ComPtr<ID3D11Texture2D> interopTexture;
  HANDLE dx{}, object{};
  bool locked{};
  GLuint interopFbo{}, interopRb{};

  void releaseInterop() {
    if (object) {
      if (locked) {
        nv.unlock(dx, 1, &object);
        locked = false;
      }
      nv.unreg(dx, object);
      object = nullptr;
    }
    if (dx) {
      nv.close(dx);
      dx = nullptr;
    }
    api.deleteFbo(1, &interopFbo);
    api.deleteRb(1, &interopRb);
    interopFbo = interopRb = 0;
    interopTexture.Reset();
    context.Reset();
    device.Reset();
  }
  void release() {
    if (!api.available()) {
      return;
    }
    releaseInterop();
    readback.destroy(api);
    resolve.destroy(api);
    api.deleteBuffers(2, pbos.data());
    pbos = {};
    pending = false;
    path = FrameTransport::None;
  }
  bool setupDxgi(SharedFrameWriter& writer) {
    if (!nv.supported() ||
        FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                 nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))) {
      return false;
    }
    dx = nv.open(device.Get());
    if (!dx) {
      return false;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &interopTexture))) {
      return false;
    }
    api.genRb(1, &interopRb);
    object = nv.reg(dx, interopTexture.Get(), interopRb, gl::renderbuffer, 2 /* WGL_ACCESS_WRITE_DISCARD_NV */);
    if (!object) {
      return false;
    }
    desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
    std::array<ComPtr<ID3D11Texture2D>, 2> slots;
    for (auto& slot : slots) {
      if (FAILED(device->CreateTexture2D(&desc, nullptr, &slot))) {
        return false;
      }
    }
    const std::array<ID3D11Texture2D*, 2> raw{slots[0].Get(), slots[1].Get()};
    return writer.configureDxgi(raw);
  }
  bool setupPbos() {
    if (!readback.allocate(api, width, height)) {
      return false;
    }
    api.genBuffers(2, pbos.data());
    const int bytes = width * height * 4;
    pixels.resize(bytes);
    for (auto pbo : pbos) {
      api.bindBuffer(gl::packBuffer, pbo);
      api.data(gl::packBuffer, bytes, nullptr, gl::streamRead);
      GLint allocated{};
      api.getBuffer(gl::packBuffer, gl::bufferSize, &allocated);
      if (allocated != bytes) {
        return false;
      }
    }
    path = FrameTransport::ShmBgraRing;
    return true;
  }
  void blit(GLuint source, GlViewport area, GLuint target, bool flip) {
    api.bindFbo(gl::readFramebuffer, source);
    api.bindFbo(gl::drawFramebuffer, target);
    api.blit(area.x, area.y, area.x + area.width, area.y + area.height,
             0, flip ? height : 0, width, flip ? 0 : height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  }
  bool publishDxgi(SharedFrameWriter& writer, GLuint source, GlViewport area, int64_t time) {
    if (!nv.lock(dx, 1, &object)) {
      return false;
    }
    locked = true;
    api.genFbo(1, &interopFbo);
    api.bindFbo(gl::drawFramebuffer, interopFbo);
    api.attach(gl::drawFramebuffer, gl::color0, gl::renderbuffer, interopRb);
    const bool complete = api.status(gl::drawFramebuffer) == gl::complete;
    if (complete) {
      blit(source, area, interopFbo, true);
    }
    api.bindFbo(gl::drawFramebuffer, source);
    if (!nv.unlock(dx, 1, &object)) {
      return false;
    }
    locked = false;
    return complete && writer.publishDxgi(context.Get(), interopTexture.Get(), time);
  }
  CaptureResult publishPbo(SharedFrameWriter& writer, GLuint source, GlViewport area, int64_t time) {
    if (!readback.allocate(api, width, height)) {
      return CaptureResult::Failed;
    }
    blit(source, area, readback.fbo, true);
    api.bindFbo(gl::readFramebuffer, readback.fbo);
    api.bindBuffer(gl::packBuffer, pbos[nextPbo]);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    glReadPixels(0, 0, width, height, gl::bgra, GL_UNSIGNED_BYTE, nullptr);
    nextPbo ^= 1;
    const int64_t readyTime = std::exchange(previousTime, time);
    if (!std::exchange(pending, true)) {
      return CaptureResult::Queued;
    }
    api.bindBuffer(gl::packBuffer, pbos[nextPbo]);
    const void* mapped = api.map(gl::packBuffer, gl::readOnly);
    if (!mapped) {
      return CaptureResult::Failed;
    }
    std::memcpy(pixels.data(), mapped, pixels.size());
    // A failed unmap invalidates the mapped data. Check before exposing it over IPC.
    if (!api.unmap(gl::packBuffer)) {
      return CaptureResult::Failed;
    }
    return writer.publishBgra(width, height, width * 4, pixels, readyTime)
               ? CaptureResult::Published : CaptureResult::Failed;
  }
};

GlFrameBridge::GlFrameBridge() = default;
GlFrameBridge::~GlFrameBridge() { reset(); }

bool GlFrameBridge::reset() {
  if (!impl_) {
    return true;
  }
  HGLRC previous = wglGetCurrentContext();
  HDC previousDc = wglGetCurrentDC();
  if (previous == impl_->owner) {
    impl_->release();
  } else {
    if (!(impl_->cleanup && wglMakeCurrent(impl_->dc, impl_->cleanup)) &&
        !wglMakeCurrent(impl_->dc, impl_->owner)) {
      wglMakeCurrent(previousDc, previous);
      return false;
    }
    impl_->release();
    wglMakeCurrent(previousDc, previous);
  }
  impl_.reset();
  return true;
}

FrameTransport GlFrameBridge::transport() const {
  return impl_ ? impl_->path : FrameTransport::None;
}

CaptureResult GlFrameBridge::capture(SharedFrameWriter& writer, GlViewport area, int width, int height,
                                     GlTransport preference, int64_t time) {
  HGLRC current = wglGetCurrentContext();
  if (!current || area.width <= 0 || area.height <= 0 || width <= 0 || height <= 0 ||
      width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) {
    return CaptureResult::Failed;
  }
  if (impl_ && impl_->owner != current && !reset()) {
    return CaptureResult::Failed;
  }
  if (!impl_) {
    impl_ = std::make_unique<Impl>();
  }
  auto& state = *impl_;
  if (!state.api.available()) {
    return CaptureResult::Failed;
  }
  CaptureState saved(state.api);
  // FBO names are context-local. Keep the expensive image storage across frames,
  // but release these attachment containers before returning the viewer context.
  struct Framebuffers {
    Impl& state;
    ~Framebuffers() {
      state.api.deleteFbo(1, &state.interopFbo);
      state.interopFbo = 0;
      state.readback.dropFramebuffer(state.api);
      state.resolve.dropFramebuffer(state.api);
    }
  } framebuffers{state};
  if (saved.drawBuffer == GL_NONE || state.api.status(gl::readFramebuffer) != gl::complete) {
    return CaptureResult::Failed;
  }
  const bool needsResolve = gl::integer(gl::samples) > 0 && (width != area.width || height != area.height);
  if (state.width != width || state.height != height || state.preference != preference ||
      state.path == FrameTransport::None) {
    state.release();
    state.width = width;
    state.height = height;
    state.preference = preference;
    if (preference == GlTransport::Auto && state.setupDxgi(writer)) {
      state.path = FrameTransport::DxgiSharedHandle;
    } else {
      state.releaseInterop();
      if (!state.setupPbos()) {
        return CaptureResult::Failed;
      }
    }
  }
  GLuint source = saved.draw;
  // A multisampled source must first resolve at 1:1 before a scaled blit is legal.
  if (needsResolve) {
    if (!state.resolve.allocate(state.api, area.width, area.height)) {
      return CaptureResult::Failed;
    }
    state.api.bindFbo(gl::readFramebuffer, source);
    state.api.bindFbo(gl::drawFramebuffer, state.resolve.fbo);
    state.api.blit(area.x, area.y, area.x + area.width, area.y + area.height, 0, 0, area.width, area.height,
                   GL_COLOR_BUFFER_BIT, GL_NEAREST);
    source = state.resolve.fbo;
    area.x = area.y = 0;
  }
  if (state.path == FrameTransport::DxgiSharedHandle) {
    if (state.publishDxgi(writer, source, area, time)) {
      return CaptureResult::Published;
    }
    state.releaseInterop();
    state.path = FrameTransport::None;
    if (!state.setupPbos()) {
      return CaptureResult::Failed;
    }
  }
  return state.publishPbo(writer, source, area, time);
}

} // namespace vcam
