#include "GlFrameBridge.h"
#include "GlApi.h"
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

using namespace vcam;
using Microsoft::WRL::ComPtr;

namespace {
void check(bool ok, const char* why) {
  if (!ok) {
    throw std::runtime_error(why);
  }
}

struct Window {
  HINSTANCE instance = GetModuleHandleW(nullptr);
  HWND hwnd{};
  HDC dc{};
  HGLRC rc{};
  Window() {
    WNDCLASSW wc{};
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.lpszClassName = L"VCamTestWGL";
    check(RegisterClassW(&wc), "RegisterClassW");
    hwnd = CreateWindowW(wc.lpszClassName, L"", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, instance, nullptr);
    check(hwnd, "CreateWindowW");
    dc = GetDC(hwnd);
    PIXELFORMATDESCRIPTOR format{};
    format.nSize = sizeof(format);
    format.nVersion = 1;
    format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    format.iPixelType = PFD_TYPE_RGBA;
    format.cColorBits = 32;
    int index = ChoosePixelFormat(dc, &format);
    check(index && SetPixelFormat(dc, index, &format), "SetPixelFormat");
    rc = wglCreateContext(dc);
    check(rc && wglMakeCurrent(dc, rc), "wglMakeCurrent");
  }
  ~Window() {
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(rc);
    ReleaseDC(hwnd, dc);
    DestroyWindow(hwnd);
    UnregisterClassW(L"VCamTestWGL", instance);
  }
};

using Pixel = std::array<uint8_t, 4>;
// Order in the consumer's top-down image.
constexpr std::array<Pixel, 4> colors{{{0,0,255,255}, {0,255,0,255}, {255,0,0,255}, {255,255,255,255}}};

void paint(int w, int h, int phase) {
  glEnable(GL_SCISSOR_TEST);
  for (int i = 0; i < 4; ++i) {
    const auto& c = colors[(i + phase) % 4];
    glScissor((i % 2) * w / 2, (i < 2) * h / 2, w / 2, h / 2);
    glClearColor(c[2] / 255.f, c[1] / 255.f, c[0] / 255.f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
  }
}

void verifyPixels(const uint8_t* pixels, size_t pitch, int w, int h, int phase) {
  check(pixels && pitch >= static_cast<size_t>(w * 4), "missing BGRA pixels");
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      auto expected = colors[((x >= w / 2) + 2 * (y >= h / 2) + phase) % 4];
      if (memcmp(pixels + y * pitch + 4 * x, expected.data(), 4)) {
        throw std::runtime_error("BGRA mismatch at (" + std::to_string(x) + ", " + std::to_string(y) + ")");
      }
    }
  }
}

// Extension advertisement alone does not guarantee that the WGL context and
// the gateway's default DXGI adapter can share a BGRA render target.
bool canShare(const gl::Api& api, ID3D11Device* device) {
  gl::NvInterop nv;
  if (!nv.supported()) {
    return false;
  }
  D3D11_TEXTURE2D_DESC desc{};
  desc.Width = desc.Height = 16;
  desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
  desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  ComPtr<ID3D11Texture2D> texture;
  check(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &texture)), "DXGI probe texture");
  HANDLE dx = nv.open(device);
  if (!dx) {
    return false;
  }
  GLuint rb{};
  api.genRb(1, &rb);
  HANDLE object = nv.reg(dx, texture.Get(), rb, gl::renderbuffer, 2);
  bool usable = object && nv.lock(dx, 1, &object);
  if (usable) {
    check(nv.unlock(dx, 1, &object), "probe unlock");
  }
  if (object) {
    check(nv.unreg(dx, object), "probe unregister");
  }
  api.deleteRb(1, &rb);
  check(nv.close(dx), "probe close");
  return usable;
}

void run() {
  Window window;
  gl::Api api;
  check(api.available(), "OpenGL framebuffer/PBO entry points missing");
  bool nv = gl::NvInterop{}.supported();
  std::cout << glGetString(GL_RENDERER) << ", WGL_NV_DX_interop2 " << (nv ? "advertised" : "unavailable") << '\n';
  const std::string name = "Local\\VCamGLTest_" + std::to_string(GetCurrentProcessId());
  SharedFrameWriter writer;
  check(writer.open(name), "open writer");
  SharedFrameReader reader(name);
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)), "create independent D3D11 consumer");
  const bool dxgi = canShare(api, device.Get());
  if (!dxgi) {
    std::cout << "DXGI unavailable for this WGL context and adapter; testing automatic fallback\n";
  }

  GlFrameBridge bridge;
  gl::Target pattern;
  check(pattern.allocate(api, 640, 360), "pattern FBO");
  GLuint hostPbo{};
  api.genBuffers(1, &hostPbo);
  api.bindBuffer(gl::packBuffer, hostPbo);
  glPixelStorei(GL_PACK_ALIGNMENT, 8);
  glPixelStorei(GL_PACK_ROW_LENGTH, 37);
  glPixelStorei(GL_PACK_SKIP_ROWS, 1);
  glPixelStorei(GL_PACK_SKIP_PIXELS, 3);
  glViewport(5, 7, 102, 66);

  uint32_t lastGeneration = 0;
  int64_t time = 100;
  auto multisample = gl::proc<void (APIENTRY*)(GLenum, GLsizei, GLenum, GLsizei, GLsizei)>(
      "glRenderbufferStorageMultisample");
  for (auto pref : {GlTransport::Auto, GlTransport::SharedMemory}) {
    for (auto width : {640, 1280}) {
      int height = width * 9 / 16;
      api.bindFbo(gl::framebuffer, pattern.fbo);
      api.bindRb(gl::renderbuffer, pattern.color);
      if (width == 1280 && multisample && gl::integer(0x8D57 /* GL_MAX_SAMPLES */) >= 2) {
        multisample(gl::renderbuffer, 2, gl::rgba8, 640, 360);
      } else {
        api.storage(gl::renderbuffer, gl::rgba8, 640, 360);
      }
      check(api.status(gl::framebuffer) == gl::complete, "resized source FBO");
      auto capture = [&](int phase) {
        paint(640, 360, phase);
        api.bindFbo(gl::readFramebuffer, pattern.fbo);
        glReadBuffer(GL_NONE);
        api.bindFbo(gl::readFramebuffer, 0);
        auto result = bridge.capture(writer, {0, 0, 640, 360}, width, height, pref, ++time);
        check(gl::integer(gl::drawBinding) == pattern.fbo && gl::integer(gl::readBinding) == 0 &&
              gl::integer(gl::renderbufferBinding) == pattern.color && gl::integer(gl::packBinding) == hostPbo &&
              gl::integer(GL_PACK_ALIGNMENT) == 8 && gl::integer(GL_PACK_ROW_LENGTH) == 37 &&
              gl::integer(GL_PACK_SKIP_ROWS) == 1 && gl::integer(GL_PACK_SKIP_PIXELS) == 3 &&
              glIsEnabled(GL_SCISSOR_TEST), "bridge changed caller state");
        GLint viewport[4];
        glGetIntegerv(GL_VIEWPORT, viewport);
        check(viewport[0] == 5 && viewport[1] == 7 && viewport[2] == 102 && viewport[3] == 66, "viewport changed");
        api.bindFbo(gl::readFramebuffer, pattern.fbo);
        check(gl::integer(GL_READ_BUFFER) == GL_NONE, "source read selection changed");
        check(glGetError() == GL_NO_ERROR, "OpenGL error");
        return result;
      };
      const bool expectDxgi = pref == GlTransport::Auto && dxgi;
      auto result = capture(0);
      const auto timestamp = time;
      if (!expectDxgi) {
        check(result == CaptureResult::Queued, "PBO did not prime");
        result = capture(1);
      }
      check(result == CaptureResult::Published, "capture failed or DXGI unexpectedly fell back");
      check(reader.poll(device.Get(), context.Get()) == FrameStatus::Fresh, "reader did not see fresh frame");
      check(reader.transport() == (expectDxgi ? FrameTransport::DxgiSharedHandle : FrameTransport::ShmBgraRing),
            "unexpected transport");
      check(reader.generation() > lastGeneration && reader.timestampHns() == timestamp, "generation/timestamp");
      lastGeneration = reader.generation();
      const auto& frame = reader.frame();
      check(frame.width == width && frame.height == height, "frame dimensions");
      if (expectDxgi) {
        D3D11_TEXTURE2D_DESC desc{};
        check(frame.gpuTexture.Get(), "missing shared texture");
        frame.gpuTexture->GetDesc(&desc);
        desc.BindFlags = desc.MiscFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        desc.Usage = D3D11_USAGE_STAGING;
        ComPtr<ID3D11Texture2D> staging;
        check(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging)), "staging texture");
        context->CopyResource(staging.Get(), frame.gpuTexture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "map staging");
        verifyPixels(static_cast<const uint8_t*>(mapped.pData), mapped.RowPitch, width, height, 0);
        context->Unmap(staging.Get(), 0);
      } else {
        verifyPixels(frame.cpuBgraData, frame.cpuStrideBytes, width, height, 0);
      }
      std::cout << (expectDxgi ? "DXGI" : "PBO/SHM") << " " << width << "x" << height
                << " generation " << lastGeneration << " verified\n";
    }
  }
  // The main viewport can also be framebuffer zero with independent front/back
  // read and draw selections. Capture its back buffer before SwapBuffers.
  api.bindFbo(gl::framebuffer, 0);
  glDrawBuffer(GL_BACK);
  glReadBuffer(GL_FRONT);
  paint(64, 64, 0);
  check(bridge.capture(writer, {0, 0, 64, 64}, 64, 64, GlTransport::SharedMemory, ++time)
        == CaptureResult::Queued, "backbuffer PBO warmup");
  paint(64, 64, 1);
  check(bridge.capture(writer, {0, 0, 64, 64}, 64, 64, GlTransport::SharedMemory, ++time)
        == CaptureResult::Published, "backbuffer publish");
  check(gl::integer(GL_READ_BUFFER) == GL_FRONT && gl::integer(GL_DRAW_BUFFER) == GL_BACK,
        "default framebuffer selection changed");
  check(reader.poll(device.Get(), context.Get()) == FrameStatus::Fresh, "backbuffer poll");
  verifyPixels(reader.frame().cpuBgraData, reader.frame().cpuStrideBytes, 64, 64, 0);
  bool released{};
  std::thread uiThread([&] { released = bridge.reset(); });
  uiThread.join();
  check(released && wglGetCurrentContext() == window.rc, "cross-thread bridge teardown");
  pattern.destroy(api);
  api.deleteBuffers(1, &hostPbo);
  check(glGetError() == GL_NO_ERROR, "GL cleanup");
}
} // namespace

int main() {
  try {
    run();
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
