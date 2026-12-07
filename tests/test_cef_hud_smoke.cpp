#include "hud_test_pixels.hpp"
#include "vcam/hud_renderer.hpp"
#include "vcam/hud_bridge.hpp"
#include "vcam/test_pattern_source.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <thread>

void runHudE2ePerf(const char* hudDir);

namespace {
using namespace std::chrono_literals;
using hud_test::require;

using hud_test::eventually;

void run(const char* hudDir, bool warp) {
  vcam::TestPatternSource source;
  Microsoft::WRL::ComPtr<ID3D11Device> device;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
  if (warp) {
    require(
        SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                    nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)),
        "Initialize WARP");
  } else {
    require(source.initialize(1280, 720), "Initialize D3D");
    device = source.device();
    context = source.context();
  }
  std::atomic<bool> ready = false;
  std::atomic<bool> hidden = false;
  auto hud = vcam::createCefHudRenderer();
  auto receive = [&](const std::string& raw) {
    const auto command = nlohmann::json::parse(raw);
    if (command == nlohmann::json{{"type", "hudReady"}, {"version", 1}}) {
      ready = true;
    } else if (command == nlohmann::json{{"type", "setHudVisibility"}, {"hidden", true}}) {
      hidden = true;
    }
  };
  vcam::HudRendererConfig cfg{1280, 720, 60, hudDir, "vcam://hud/index.html", {}};
  require(hud->initialize(cfg, device.Get(), context.Get(), receive,
                          [](const auto& msg) { std::cout << msg << std::endl; }),
          "Initialize CEF");
  require(eventually([&] { return ready.load() && hud->isReady(); }), "No native hudReady from offline HUD");
  hud->postHostMessageJson(vcam::HudBridge::viewport(1280, 720).dump());
  auto snapshot = vcam::HudBridge{}.snapshot();
  snapshot["state"]["connection"]["cameraName"] = "Camera \"A\"\\take\n镜头";
  snapshot["state"]["viewfinder"]["language"] = "en";
  snapshot["state"]["viewfinder"]["resolvedLanguage"] = "en";
  snapshot["state"]["viewfinder"]["matteAspect"] = "4:3";
  snapshot["state"]["viewfinder"]["matteOpacity"] = 1;
  hud->postHostMessageJson(snapshot.dump());

  uint64_t inspected{};
  require(eventually([&] {
            const auto frame = hud->latestFrame();
            if (!frame.gpuTexture || frame.generation == inspected || frame.width != 1280 ||
                frame.height != 720) {
              return false;
            }
            inspected = frame.generation;
            auto pixels = hud_test::readPixels(device.Get(), context.Get(), frame.gpuTexture.Get());
            return pixels[frame.width * 360 + 1] == 0xff000000u &&
                   std::ranges::any_of(pixels, [](uint32_t p) { return (p >> 24) == 0; }) &&
                   std::ranges::any_of(pixels, [](uint32_t p) { return (p >> 24) > 0; });
          }),
          "Expected transparent and visible pixels in the same painted frame");

  vcam::TouchMessage touch{vcam::TouchEventKind::Start,
                           {{.normX = 0.3f, .normY = 0.6f, .fingerId = 1, .normForce = 1, .valid = true},
                            {.normX = 0.7f, .normY = 0.6f, .fingerId = 2, .normForce = 1, .valid = true}}};
  hud->sendTouch(touch);
  touch.kind = vcam::TouchEventKind::Move;
  touch.points[0].normX += 0.05f;
  hud->sendTouch(touch);
  touch.kind = vcam::TouchEventKind::End;
  touch.points.resize(1);
  touch.points[0].valid = false;
  hud->sendTouch(touch);
  hud->cancelAllTouches();
  // Tap the eye at the right end of the centered status bar in this 1280x720 fixture.
  vcam::TouchMessage eye{
      vcam::TouchEventKind::Start,
      {{.normX = 772.f / 1280, .normY = 32.f / 720, .fingerId = 3, .normForce = 1, .valid = true}}};
  hud->sendTouch(eye);
  eye.kind = vcam::TouchEventKind::End;
  hud->sendTouch(eye);
  require(eventually([&] { return hidden.load(); }), "Touch did not activate the eye control");
  hud->postHostMessageJson(nlohmann::json{
      {"type", "stringPromptResult"}, {"requestId", 7}, {"cancelled", false}, {"text", "one\n\"two\"\\三"}}
                               .dump());
  hud->postHostMessageJson(nlohmann::json{
      {"type", "statePatch"},
      {"version", 1},
      {"patch", {{"viewfinder", {{"language", "zh-CN"}, {"resolvedLanguage", "zh-CN"}}}}}}
                               .dump());
  hud->resize(844, 390);
  hud->postHostMessageJson(vcam::HudBridge::viewport(844, 390).dump());
  require(eventually([&] {
            auto f = hud->latestFrame();
            return f.gpuTexture && f.width == 844 && f.height == 390 && f.generation > inspected;
          }),
          "No resized 844x390 frame");
  hud->shutdown();
}
} // namespace

int main(int argc, char** argv) {
  int result = 0;
  try {
    require(argc >= 2, "Expected built HUD path");
    if (argc == 3 && std::string_view(argv[2]) == "--perf") {
      runHudE2ePerf(argv[1]);
    } else {
      run(argv[1], argc == 3 && std::string_view(argv[2]) == "--warp");
    }
  } catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    result = 1;
  }
  vcam::shutdownHudRuntime();
  const auto cache =
      std::filesystem::temp_directory_path() / ("vcam_cef_cache_" + std::to_string(GetCurrentProcessId()));
  if (std::filesystem::exists(cache)) {
    std::cerr << "CEF cache still present: " << cache << std::endl;
    return 1;
  }
  if (result == 0) {
    std::cout << "Verified native HUD bridge, transparent paint, touch, resize and shutdown" << std::endl;
  }
  return result;
}
