#include "ORVCamCapture.h"
#include "GlApi.h"
#include <algorithm>
#include <fbsdk/fbrenderer.h>

using namespace vcam;
namespace {
struct RestoreContext {
  HDC dc = wglGetCurrentDC();
  HGLRC context = wglGetCurrentContext();
  ~RestoreContext() { wglMakeCurrent(dc, context); }
};
}

// Isolate SDK rendering (including shaders, VAOs and the default backbuffer) from
// the viewer. Only the scene's shareable GL objects are visible to both contexts.
struct ORVCamCapture::Offscreen {
  HGLRC host{}, context{};
  HWND window{};
  HDC dc{};
  std::unique_ptr<FBRenderer> renderer;
  gl::Target target;
  ~Offscreen() {
    RestoreContext restore;
    if (context && wglMakeCurrent(dc, context)) {
      renderer.reset();
      gl::Api api;
      if (api.available()) {
        target.destroy(api);
      }
      wglMakeCurrent(nullptr, nullptr);
    }
    if (context) {
      wglDeleteContext(context);
    }
    if (window) {
      ReleaseDC(window, dc);
      if (GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId()) {
        DestroyWindow(window);
      } else {
        PostMessageW(window, WM_CLOSE, 0, 0);
      }
    }
  }

  bool init() {
    host = wglGetCurrentContext();
    HDC viewer = wglGetCurrentDC();
    window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, nullptr, nullptr);
    if (!window) {
      return false;
    }
    dc = GetDC(window);
    PIXELFORMATDESCRIPTOR format{};
    const int index = GetPixelFormat(viewer);
    if (!DescribePixelFormat(viewer, index, sizeof(format), &format) || !SetPixelFormat(dc, index, &format)) {
      return false;
    }
    auto create = gl::proc<HGLRC (WINAPI*)(HDC, HGLRC, const int*)>("wglCreateContextAttribsARB");
    if (create) {
      context = create(dc, host, nullptr);
    } else {
      context = wglCreateContext(dc);
      if (!context || !wglShareLists(host, context)) {
        return false;
      }
    }
    if (!context || !wglMakeCurrent(dc, context)) {
      return false;
    }
    // toolview3d constructs its own FBRenderer(0) for a secondary view.
    renderer = std::make_unique<FBRenderer>(nullptr);
    renderer->AutoEvaluate = false;
    renderer->EvaluateMode = false;
    return true;
  }

  CaptureResult render(FBCamera* camera, const VCamCaptureSettings& s, GlFrameBridge& bridge,
                       SharedFrameWriter& writer, int64_t timestamp) {
    RestoreContext restore;
    if (!renderer && !init()) {
      return CaptureResult::Failed;
    }
    if (!wglMakeCurrent(dc, context)) {
      return CaptureResult::Failed;
    }
    gl::Api api;
    if (!api.available() || !target.allocate(api, s.width, s.height, true)) {
      return CaptureResult::Failed;
    }

    const auto pane = renderer->GetSelectedPaneIndex();
    FBCamera* previous = renderer->GetCameraInPane(pane);
    const bool switched = renderer->IsCameraSwitcherInPane(pane);
    if (previous != camera) {
      renderer->SetCameraInPane(camera, pane);
    }
    struct RestorePane {
      FBRenderer& renderer;
      unsigned pane;
      FBCamera* previous;
      bool changed, switcher;
      ~RestorePane() {
        if (changed && previous) {
          renderer.SetCameraInPane(previous, pane);
          if (switcher) {
            renderer.SetCameraSwitcherInPane(pane, true);
          }
        }
      }
    } paneGuard{*renderer, pane, previous, previous != camera, switched};
    auto* options = renderer->GetViewingOptions();
    if (!options || renderer->GetCameraInPane(pane) != camera) {
      return CaptureResult::Failed;
    }
    // Restore even if this SDK implements viewing options as aliases of the main viewer.
    const bool time = options->ShowTimeCode(), safe = options->ShowSafeArea(), label = options->ShowCameraLabel();
    const int display = options->DisplayWhat();
    options->ShowTimeCode() = options->ShowSafeArea() = options->ShowCameraLabel() = false;
    options->DisplayWhat() = kFBDisplayNone;
    renderer->SetViewingOptions(*options);

    api.bindFbo(gl::framebuffer, target.fbo);
    glViewport(0, 0, s.width, s.height);
    auto stillBound = [&] {
      return wglGetCurrentContext() == context && GLuint(gl::integer(gl::drawBinding)) == target.fbo;
    };
    bool rendered = false;
    if (stillBound() && renderer->RenderBegin(0, 0, s.width, s.height)) {
      if (stillBound() && renderer->PreRender() && stillBound()) {
        glDisable(GL_SCISSOR_TEST);
        glDepthMask(GL_TRUE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        FBColor background = camera->BackGroundColor;
        glClearColor(static_cast<float>(background[0]), static_cast<float>(background[1]),
                     static_cast<float>(background[2]), 1.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        rendered = renderer->Render() && stillBound();
      }
      rendered = renderer->RenderEnd() && rendered && stillBound();
    }
    options = renderer->GetViewingOptions();
    if (options) {
      options->ShowTimeCode() = time;
      options->ShowSafeArea() = safe;
      options->ShowCameraLabel() = label;
      options->DisplayWhat() = display;
      renderer->SetViewingOptions(*options);
    }
    if (!rendered) {
      return CaptureResult::Failed;
    }
    return bridge.capture(writer, {0, 0, s.width, s.height}, s.width, s.height, s.transport, timestamp);
  }
};

ORVCamCapture::ORVCamCapture() = default;
ORVCamCapture::~ORVCamCapture() { stop(); }
bool ORVCamCapture::start() {
  stop();
  return writer_.open();
}
void ORVCamCapture::stop() {
  bridge_.reset();
  offscreen_.reset();
  writer_.close();
  stats_ = {};
  rateStart_ = nextFrame_ = {};
  rateFrames_ = 0;
  viewportFallback_ = false;
  lastCamera_ = nullptr;
}

void ORVCamCapture::afterRender(FBCamera* camera, const VCamCaptureSettings& s) {
  const auto now = Clock::now();
  if (now < nextFrame_ || !wglGetCurrentContext()) {
    return;
  }
  const auto period = std::chrono::nanoseconds(1'000'000'000 / s.maxFps);
  // Keep fractional phase when render callbacks straddle a nominal frame boundary.
  nextFrame_ = std::max(now - period / 2, nextFrame_) + period;
  if (s != lastSettings_ || lastCamera_ != camera || (offscreen_ && offscreen_->host != wglGetCurrentContext())) {
    bridge_.reset();
    offscreen_.reset();
    viewportFallback_ = false;
    lastSettings_ = s;
    lastCamera_ = camera;
  }
  const auto timestamp = std::chrono::duration_cast<std::chrono::duration<int64_t, std::ratio<1, 10000000>>>(
      now.time_since_epoch()).count();
  CaptureResult result = CaptureResult::Failed;
  const char* mode = "OffscreenCamera";
  if (camera && s.mode != VCamMode::MainViewport && !viewportFallback_) {
    if (!offscreen_) {
      offscreen_ = std::make_unique<Offscreen>();
    }
    result = offscreen_->render(camera, s, bridge_, writer_, timestamp);
    if (result == CaptureResult::Failed) {
      bridge_.reset();
      offscreen_.reset();
      viewportFallback_ = s.mode == VCamMode::Auto;
      if (s.mode == VCamMode::OffscreenCamera) {
        nextFrame_ = now + std::chrono::seconds(1);
      }
    }
  }
  if (s.mode == VCamMode::MainViewport || (s.mode == VCamMode::Auto && result == CaptureResult::Failed)) {
    GLint vp[4]{};
    glGetIntegerv(GL_VIEWPORT, vp);
    mode = "MainViewport";
    result = bridge_.capture(writer_, {vp[0], vp[1], vp[2], vp[3]}, s.width, s.height, s.transport, timestamp);
  }
  if (result != CaptureResult::Published) {
    if (result == CaptureResult::Failed) {
      stats_.mode = "Capture unavailable";
      stats_.fps = 0;
      stats_.width = stats_.height = 0;
      stats_.transport = "None";
    }
    return;
  }
  stats_.width = s.width;
  stats_.height = s.height;
  stats_.mode = mode;
  stats_.transport = bridge_.transport() == FrameTransport::DxgiSharedHandle ? "DXGI" : "PBO/SHM";
  stats_.generation = writer_.generation();
  ++stats_.frames;
  if (rateStart_ == Clock::time_point{}) {
    rateStart_ = now;
    rateFrames_ = stats_.frames;
  }
  double seconds = std::chrono::duration<double>(now - rateStart_).count();
  if (seconds >= 1) {
    stats_.fps = (stats_.frames - rateFrames_) / seconds;
    rateFrames_ = stats_.frames;
    rateStart_ = now;
  }
}
