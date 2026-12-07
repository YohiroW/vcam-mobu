#include "vcam/hud_renderer.hpp"
#include "vcam/hud_bridge.hpp"
#include "cef_scheme.hpp"
#include "include/cef_app.h"
#include "include/cef_client.h"
#include <d3d11_1.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <future>
#include <iostream>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace vcam {
namespace {
using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

class UiTask final : public CefTask {
public:
  explicit UiTask(std::function<void()> fn) : fn_(std::move(fn)) {}
  void Execute() override { fn_(); }

private:
  std::function<void()> fn_;
  IMPLEMENT_REFCOUNTING(UiTask);
};

class BrowserApp final : public CefApp {
public:
  void OnRegisterCustomSchemes(CefRawPtr<CefSchemeRegistrar> registrar) override {
    registerHudScheme(registrar);
  }
  void OnBeforeCommandLineProcessing(const CefString&, CefRefPtr<CefCommandLine> line) override {
    line->AppendSwitch("disable-background-timer-throttling");
    line->AppendSwitch("disable-renderer-backgrounding");
    line->AppendSwitch("disable-backgrounding-occluded-windows");
    line->AppendSwitchWithValue("autoplay-policy", "no-user-gesture-required");
  }

private:
  IMPLEMENT_REFCOUNTING(BrowserApp);
};

enum class Runtime { Unused, Running, Finished };
Runtime runtime{};
fs::path cachePath;

bool startRuntime(const HudRendererConfig& cfg, const IHudRenderer::Callback& log) {
  if (runtime != Runtime::Unused) {
    return runtime == Runtime::Running;
  }
  wchar_t exe[32768]{};
  GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
  const auto lib = fs::path(exe).parent_path() / L"libcef.dll";
  // Delay loading lets the gateway serve video with --no-hud or a missing runtime.
  HMODULE module = LoadLibraryExW(lib.c_str(), nullptr,
                                  LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  if (!module) {
    if (log) {
      log("[HUD] Could not load the staged libcef.dll.");
    }
    return false;
  }
  const auto releaseModule = [](HINSTANCE handle) { FreeLibrary(handle); };
  std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(releaseModule)> loaded(module, releaseModule);
  auto helper =
      cfg.subprocessPath.empty()
          ? fs::path(exe).parent_path() / L"vcam_hud_helper.exe"
          : fs::absolute(fs::path(std::u8string(cfg.subprocessPath.begin(), cfg.subprocessPath.end())));
  if (!fs::is_regular_file(helper)) {
    if (log) {
      log("[HUD] Missing CEF subprocess executable.");
    }
    return false;
  }
  cachePath = fs::temp_directory_path() / ("vcam_cef_cache_" + std::to_string(GetCurrentProcessId()));
  CefSettings settings;
  settings.no_sandbox = true;
  settings.multi_threaded_message_loop = true;
  settings.windowless_rendering_enabled = true;
  settings.background_color = CefColorSetARGB(0, 0, 0, 0);
  settings.log_severity = LOGSEVERITY_WARNING;
  CefString(&settings.browser_subprocess_path) = helper.wstring();
  CefString(&settings.root_cache_path) = cachePath.wstring();
  // Chromium's process-wide logger can retain its handle beyond CefShutdown.
  CefString(&settings.log_file) = (fs::path(exe).parent_path() / L"vcam_cef.log").wstring();
  const bool ok = CefInitialize(CefMainArgs(GetModuleHandleW(nullptr)), settings, new BrowserApp, nullptr);
  runtime = ok ? Runtime::Running : Runtime::Finished;
  return ok;
}

class HudClient final : public CefClient,
                        public CefRenderHandler,
                        public CefLifeSpanHandler,
                        public CefLoadHandler {
public:
  HudClient(const HudRendererConfig& cfg, ID3D11Device* device, ID3D11DeviceContext* context,
            IHudRenderer::Callback message, IHudRenderer::Callback log)
      : layout_(computeHudViewportLayout(cfg.width, cfg.height)), device_(device), context_(context),
        message_(std::move(message)), log_(std::move(log)),
        url_(cfg.urlOverride.empty() ? "vcam://hud/index.html" : cfg.urlOverride),
        fps_(std::clamp(cfg.fps, 15u, 60u)) {
    device_.As(&device1_);
    ComPtr<ID3D10Multithread> threading;
    if (SUCCEEDED(context_.As(&threading))) {
      threading->SetMultithreadProtected(TRUE);
    }
    std::error_code ec;
    if (!cfg.hudDir.empty()) {
      root_ = fs::canonical(std::u8string(cfg.hudDir.begin(), cfg.hudDir.end()), ec);
    }
  }

  bool create(bool accelerated) {
    if (closing_) {
      signalClosed();
      return false;
    }
    if (!requestContext_) {
      requestContext_ = CefRequestContext::CreateContext(CefRequestContextSettings{}, nullptr);
      if (!root_.empty()) {
        requestContext_->RegisterSchemeHandlerFactory("vcam", "hud", createHudSchemeFactory(root_));
      }
    }
    CefWindowInfo window;
    window.SetAsWindowless(nullptr);
    window.shared_texture_enabled = accelerated && device1_ && !softwareDevice();
    CefBrowserSettings settings;
    settings.windowless_frame_rate = fps_;
    settings.background_color = CefColorSetARGB(0, 0, 0, 0);
    if (!CefBrowserHost::CreateBrowserSync(window, this, url_, settings, nullptr, requestContext_)) {
      if (log_) {
        log_("[HUD] Could not create offscreen browser.");
      }
      signalClosed();
      return false;
    } else if (window.shared_texture_enabled) {
      // On some hybrid adapters or software devices Chromium never exports a handle.
      auto checkPaint = [id = browser_->GetIdentifier()] {
        if (auto browser = CefBrowserHost::GetBrowserByIdentifier(id)) {
          auto* client = static_cast<HudClient*>(browser->GetHost()->GetClient().get());
          if (!client->latest().gpuTexture) {
            client->useSoftwarePaint();
          }
        }
      };
      CefPostDelayedTask(TID_UI, new UiTask(checkPaint), 3500);
    }
    return true;
  }

  CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    browser_ = browser;
    browser_->GetHost()->SetFocus(true);
  }
  void OnBeforeClose(CefRefPtr<CefBrowser>) override {
    browser_ = nullptr;
    ready = false;
    fingers_.clear();
    if (retrySoftware_ && !closing_) {
      retrySoftware_ = false;
      CefPostTask(TID_UI, new UiTask([self = CefRefPtr<HudClient>(this)] { self->create(false); }));
      return;
    }
    signalClosed();
  }
  void OnLoadStart(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, TransitionType) override {
    if (frame->IsMain()) {
      ready = false;
      cancel();
    }
  }
  void OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, ErrorCode error,
                   const CefString& reason, const CefString&) override {
    if (frame->IsMain() && !closing_ && error != ERR_ABORTED && log_) {
      log_("[HUD] Could not load HUD entry page: " + reason.ToString());
    }
  }
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, CefProcessId source,
                                CefRefPtr<CefProcessMessage> msg) override {
    if (source != PID_RENDERER || !frame->IsMain() || msg->GetName() != "vcam_hud_msg" || closing_) {
      return false;
    }
    auto args = msg->GetArgumentList();
    if (args->GetSize() != 1 || args->GetType(0) != VTYPE_STRING) {
      return true;
    }
    auto raw = args->GetString(0).ToString();
    auto json = nlohmann::json::parse(raw, nullptr, false);
    if (json.is_object() && json.size() == 2 && json.contains("type") && json["type"] == "hudReady" &&
        json.contains("version") && json["version"] == 1) {
      ready = true;
      for (const auto& script : pending_) {
        frame->ExecuteJavaScript(script, frame->GetURL(), 0);
      }
      pending_.clear();
    }
    if (message_) {
      message_(raw);
    }
    return true;
  }
  void post(std::string script) {
    if (closing_) {
      return;
    }
    if (ready && browser_) {
      auto frame = browser_->GetMainFrame();
      frame->ExecuteJavaScript(script, frame->GetURL(), 0);
    } else {
      pending_.push_back(std::move(script));
    }
  }

  void GetViewRect(CefRefPtr<CefBrowser>, CefRect& rect) override {
    rect = CefRect(0, 0, layout_.logicalWidth, layout_.logicalHeight);
  }
  bool GetScreenInfo(CefRefPtr<CefBrowser>, CefScreenInfo& info) override {
    info.device_scale_factor = layout_.deviceScaleFactor;
    info.rect = info.available_rect = CefRect(0, 0, layout_.logicalWidth, layout_.logicalHeight);
    return true;
  }
  void resize(uint32_t w, uint32_t h) {
    if (layout_.physicalWidth == w && layout_.physicalHeight == h) {
      return;
    }
    layout_ = computeHudViewportLayout(w, h);
    if (browser_) {
      browser_->GetHost()->NotifyScreenInfoChanged();
      browser_->GetHost()->WasResized();
    }
  }

  void OnPaint(CefRefPtr<CefBrowser>, PaintElementType type, const RectList&, const void* pixels, int w,
               int h) override {
    if (type != PET_VIEW || closing_ || !ensureBack(w, h)) {
      return;
    }
    context_->UpdateSubresource(back_.Get(), 0, nullptr, pixels, w * 4, 0);
    publish(w, h, false);
  }
  void OnAcceleratedPaint(CefRefPtr<CefBrowser>, PaintElementType type, const RectList&,
                          const CefAcceleratedPaintInfo& info) override {
    if (type != PET_VIEW || closing_ || retrySoftware_) {
      return;
    }
    ComPtr<ID3D11Texture2D> shared;
    if (!device1_ ||
        FAILED(device1_->OpenSharedResource1(info.shared_texture_handle, IID_PPV_ARGS(&shared)))) {
      useSoftwarePaint();
      return;
    }
    D3D11_TEXTURE2D_DESC desc{};
    shared->GetDesc(&desc);
    const auto& rect = info.extra.visible_rect;
    const UINT w = rect.width > 0 ? rect.width : desc.Width;
    const UINT h = rect.height > 0 ? rect.height : desc.Height;
    if ((desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM && desc.Format != DXGI_FORMAT_B8G8R8A8_TYPELESS) ||
        !ensureBack(w, h)) {
      useSoftwarePaint();
      return;
    }
    ComPtr<IDXGIKeyedMutex> keyed;
    if (desc.MiscFlags & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX) {
      if (FAILED(shared.As(&keyed)) || keyed->AcquireSync(0, 16) != S_OK) {
        return;
      }
    }
    D3D11_BOX box{UINT(rect.x), UINT(rect.y), 0, UINT(rect.x) + w, UINT(rect.y) + h, 1};
    context_->CopySubresourceRegion(back_.Get(), 0, 0, 0, 0, shared.Get(), 0, &box);
    context_->Flush();
    if (keyed) {
      keyed->ReleaseSync(0);
    }
    publish(w, h, true);
  }

  HudTextureFrame latest() const {
    std::lock_guard lock(frameMutex_);
    return front_;
  }

  void touch(const TouchMessage& msg) {
    if (!browser_ || closing_) {
      return;
    }
    for (auto& pt : msg.points) {
      auto it = fingers_.find(pt.fingerId);
      if (!pt.valid && it == fingers_.end()) {
        continue;
      }
      CefTouchEvent ev;
      ev.pointer_type = CEF_POINTER_TYPE_TOUCH;
      ev.id = pt.fingerId;
      ev.x = std::clamp(pt.normX * layout_.logicalWidth, 0.f, float(layout_.logicalWidth - 1));
      ev.y = std::clamp(pt.normY * layout_.logicalHeight, 0.f, float(layout_.logicalHeight - 1));
      ev.radius_x = ev.radius_y = 10.f;
      ev.rotation_angle = 0.f;
      ev.pressure = msg.kind == TouchEventKind::End ? 0.f : (pt.normForce > 0.f ? pt.normForce : 1.f);
      if (msg.kind == TouchEventKind::Start) {
        if (!pt.valid || it != fingers_.end()) {
          continue;
        }
        ev.type = CEF_TET_PRESSED;
        fingers_[ev.id] = {ev.x, ev.y};
      } else if (msg.kind == TouchEventKind::Move) {
        ev.type = CEF_TET_MOVED;
        if (it != fingers_.end()) {
          it->second = {ev.x, ev.y};
        }
      } else {
        if (it == fingers_.end()) {
          continue;
        }
        ev.type = CEF_TET_RELEASED;
        fingers_.erase(it);
      }
      browser_->GetHost()->SendTouchEvent(ev);
    }
  }
  void cancel() {
    for (const auto& [id, position] : fingers_) {
      CefTouchEvent ev;
      ev.id = id;
      ev.x = position.first;
      ev.y = position.second;
      ev.type = CEF_TET_CANCELLED;
      ev.pointer_type = CEF_POINTER_TYPE_TOUCH;
      browser_->GetHost()->SendTouchEvent(ev);
    }
    fingers_.clear();
  }
  void close() {
    closing_ = true;
    cancel();
    message_ = {};
    if (browser_) {
      browser_->GetHost()->CloseBrowser(true);
    } else {
      signalClosed();
    }
  }
  bool waitClosed() {
    std::unique_lock lock(closeMutex_);
    return closedCv_.wait_for(lock, 10s, [&] { return closed_; });
  }

  std::atomic<bool> ready{false};

private:
  void useSoftwarePaint() {
    if (!closing_ && !retrySoftware_ && browser_) {
      retrySoftware_ = true;
      if (log_) {
        log_("[HUD] Shared paint texture unavailable on this device. Switching to software paint.");
      }
      browser_->GetHost()->CloseBrowser(true);
    }
  }
  bool softwareDevice() const {
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIAdapter1> adapter1;
    DXGI_ADAPTER_DESC1 desc{};
    return SUCCEEDED(device_.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
           SUCCEEDED(adapter.As(&adapter1)) && SUCCEEDED(adapter1->GetDesc1(&desc)) &&
           (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
  }
  void signalClosed() {
    requestContext_ = nullptr;
    std::lock_guard lock(closeMutex_);
    closed_ = true;
    closedCv_.notify_all();
  }
  bool ensureBack(UINT w, UINT h) {
    D3D11_TEXTURE2D_DESC desc{};
    if (back_) {
      back_->GetDesc(&desc);
      if (desc.Width == w && desc.Height == h) {
        return true;
      }
    }
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    return SUCCEEDED(device_->CreateTexture2D(&desc, nullptr, back_.ReleaseAndGetAddressOf()));
  }
  void publish(UINT w, UINT h, bool sharedTexture) {
    bool first;
    {
      std::lock_guard lock(frameMutex_);
      front_.gpuTexture.Swap(back_);
      front_.width = w;
      front_.height = h;
      first = front_.generation++ == 0;
    }
    if (first && log_) {
      log_(sharedTexture ? "[HUD] Receiving shared GPU textures." : "[HUD] Uploading software paint.");
    }
  }

  // CEF owns browser, input and back buffer on the UI thread. Consumers borrow
  // a ref-counted front buffer for the next draw on the protected D3D context.
  HudViewportLayout layout_;
  ComPtr<ID3D11Device> device_;
  ComPtr<ID3D11Device1> device1_;
  ComPtr<ID3D11DeviceContext> context_;
  IHudRenderer::Callback message_, log_;
  std::string url_;
  uint32_t fps_;
  fs::path root_;
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<CefRequestContext> requestContext_;
  std::vector<std::string> pending_;
  std::unordered_map<uint8_t, std::pair<float, float>> fingers_;
  mutable std::mutex frameMutex_;
  HudTextureFrame front_;
  ComPtr<ID3D11Texture2D> back_;
  std::mutex closeMutex_;
  std::condition_variable closedCv_;
  bool closing_{}, closed_{}, retrySoftware_{};
  IMPLEMENT_REFCOUNTING(HudClient);
};

class CefHudRenderer final : public IHudRenderer {
public:
  ~CefHudRenderer() override { shutdown(); }
  bool initialize(const HudRendererConfig& cfg, ID3D11Device* device, ID3D11DeviceContext* context,
                  Callback message, Callback log) override {
    shutdown();
    if (!device || !context || !cfg.width || !cfg.height || !startRuntime(cfg, log)) {
      return false;
    }
    client_ = new HudClient(cfg, device, context, std::move(message), log);
    log_ = std::move(log);
    auto created = std::make_shared<std::promise<bool>>();
    auto result = created->get_future();
    if (!CefPostTask(TID_UI, new UiTask([c = client_, created] { created->set_value(c->create(true)); }))) {
      client_ = nullptr;
      return false;
    }
    return result.wait_for(10s) == std::future_status::ready && result.get();
  }
  void shutdown() override {
    if (client_) {
      CefPostTask(TID_UI, new UiTask([c = client_] { c->close(); }));
      if (!client_->waitClosed() && log_) {
        log_("[HUD] Timed out closing offscreen browser.");
      }
      client_ = nullptr;
    }
  }
  void resize(uint32_t w, uint32_t h) override {
    if (client_ && w && h) {
      CefPostTask(TID_UI, new UiTask([c = client_, w, h] { c->resize(w, h); }));
    }
  }
  void sendTouch(const TouchMessage& touch) override {
    if (client_) {
      CefPostTask(TID_UI, new UiTask([c = client_, touch] { c->touch(touch); }));
    }
  }
  void cancelAllTouches() override {
    if (client_) {
      CefPostTask(TID_UI, new UiTask([c = client_] { c->cancel(); }));
    }
  }
  void postHostMessageJson(std::string_view raw) override {
    if (client_) {
      auto escaped = nlohmann::json(std::string(raw)).dump(-1, ' ', true);
      auto script = "window.vcamHud&&window.vcamHud.onHostMessageJson(" + escaped + ");";
      CefPostTask(TID_UI, new UiTask([c = client_, script = std::move(script)]() mutable {
                    c->post(std::move(script));
                  }));
    }
  }
  HudTextureFrame latestFrame() const override { return client_ ? client_->latest() : HudTextureFrame{}; }
  bool isReady() const noexcept override { return client_ && client_->ready.load(); }

private:
  CefRefPtr<HudClient> client_;
  Callback log_;
};
} // namespace

std::unique_ptr<IHudRenderer> createCefHudRenderer() { return std::make_unique<CefHudRenderer>(); }
void shutdownHudRuntime() {
  if (runtime == Runtime::Running) {
    CefShutdown();
    runtime = Runtime::Finished;
  }
  if (!cachePath.empty()) {
    std::error_code ec;
    // Chromium utility processes may still be releasing profile files on Windows.
    for (int attempt = 0; attempt < 100; ++attempt) {
      fs::remove_all(cachePath, ec);
      if (!ec) {
        cachePath.clear();
        return;
      }
      std::this_thread::sleep_for(50ms);
    }
    std::cerr << "[HUD] Could not remove " << cachePath << ": " << ec.message() << '\n';
  }
}
} // namespace vcam
