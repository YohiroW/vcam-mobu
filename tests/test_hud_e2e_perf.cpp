#include "hud_test_pixels.hpp"
#include "vcam/d3d11_hud_compositor.hpp"
#include "vcam/hud_bridge.hpp"
#include "vcam/hud_renderer.hpp"
#include "vcam/mf_h264_encoder.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <format>
#include <iostream>
#include <mutex>
#include <numeric>

namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Milliseconds = std::chrono::duration<double, std::milli>;
using Json = nlohmann::json;
using hud_test::eventually;
using hud_test::require;

void resizeHud(vcam::IHudRenderer& hud, uint32_t width, uint32_t height) {
  hud.resize(width, height);
  hud.postHostMessageJson(vcam::HudBridge::viewport(width, height).dump());
}

void checkPaint(vcam::IHudRenderer& hud, const vcam::TestPatternSource& source, uint32_t width,
                uint32_t height) {
  const auto layout = vcam::computeHudViewportLayout(width, height);
  uint64_t inspected = 0;
  require(eventually([&] {
    const auto frame = hud.latestFrame();
    if (!frame.gpuTexture || frame.generation == inspected) {
      return false;
    }
    inspected = frame.generation;
    D3D11_TEXTURE2D_DESC desc{};
    frame.gpuTexture->GetDesc(&desc);
    // Rounding the view to whole DIPs can shift the physical edge by a pixel at fractional scale.
    if (desc.Width != frame.width || desc.Height != frame.height ||
        std::abs(double(desc.Width) - width) > 2 || std::abs(double(desc.Height) - height) > 2) {
      return false;
    }
    const auto pixels = hud_test::readPixels(source.device(), source.context(), frame.gpuTexture.Get());
    const auto alphaAt = [&](uint32_t x, uint32_t y) { return pixels[size_t(y) * desc.Width + x] >> 24; };
    const auto chromeX = uint32_t((layout.safeLeft + 60) * layout.deviceScaleFactor);
    const auto chromeY = uint32_t((layout.safeTop + 32) * layout.deviceScaleFactor);
    // Sample the collapsed focal summary and the clear viewfinder just beyond the center reticle.
    if (alphaAt(chromeX, chromeY) == 0 || alphaAt(desc.Width * 55 / 100, desc.Height / 2) != 0) {
      return false;
    }
    std::cout << std::format("[HUD] {}x{} paint, {}x{} DIP @ {}x\n", desc.Width, desc.Height,
                             layout.logicalWidth, layout.logicalHeight, layout.deviceScaleFactor);
    return true;
  }), "Missing resized HUD texture with clear viewfinder and visible readout");
}

struct TouchResults {
  std::atomic<bool> ready{}, auditReady{}, bothMoving{}, neutral{}, killRoll{}, languageSelected{};
  std::mutex mutex;
  std::condition_variable reply;
  Json report;

  void receive(const std::string& raw) {
    const auto cmd = nlohmann::json::parse(raw);
    if (cmd["type"] == "auditReady") {
      auditReady = true;
      return;
    }
    if (cmd["type"] == "auditResult") {
      std::lock_guard lock(mutex);
      report = cmd;
      reply.notify_one();
      return;
    }
    if (!vcam::HudBridge::validCommand(cmd)) {
      return;
    }
    if (cmd["type"] == "hudReady") {
      ready = true;
    } else if (cmd["type"] == "joystickInput") {
      const auto& move = cmd.at("move");
      const auto& look = cmd.at("look");
      if (move[0] > 0.2 && move[2] > 0.2 && move[1] > 0.2 && look[0] > 0.2) {
        bothMoving = true;
      } else if (bothMoving && move == std::array{0, 0, 0} && look == std::array{0, 0}) {
        neutral = true;
      }
    } else if (cmd["type"] == "setModifiers" && cmd.value("killRoll", false)) {
      killRoll = true;
    } else if (cmd["type"] == "setLanguage" && cmd["language"] == "zh-CN") {
      languageSelected = true;
    }
  }

  Json probe(vcam::IHudRenderer& hud, const Json& request) {
    std::unique_lock lock(mutex);
    report = nullptr;
    hud.postHostMessageJson(request.dump());
    require(reply.wait_for(lock, 10s, [&] { return !report.is_null(); }), "Layout probe timed out");
    if (report.contains("error")) {
      throw std::runtime_error(report.at("error").get<std::string>());
    }
    return report.value("result", Json{});
  }
};

void tapHud(vcam::IHudRenderer& hud, const std::array<float, 2>& center) {
  vcam::TouchMessage touch{
      vcam::TouchEventKind::Start,
      {{.normX = center[0], .normY = center[1], .fingerId = 3, .valid = true}}};
  hud.sendTouch(touch);
  touch.kind = vcam::TouchEventKind::End;
  hud.sendTouch(touch);
}

void checkLanguageSelect(vcam::IHudRenderer& hud, TouchResults& results) {
  results.languageSelected = false;
  auto probe = [&](const char* step) {
    return results.probe(hud, {{"type", "auditLanguageSelect"}, {"step", step}});
  };
  require(eventually([&] { return hud.latestFrame().gpuTexture.Get() != nullptr; }), "No initial HUD paint");
  const auto before = hud.latestFrame().generation;
  const auto trigger = probe("trigger").get<std::array<float, 2>>();
  require(eventually([&] { return hud.latestFrame().generation > before; }), "No language panel paint");
  tapHud(hud, trigger);
  tapHud(hud, probe("option").get<std::array<float, 2>>());
  require(eventually([&] { return results.languageSelected.load(); }, 1200ms),
          "Native tap did not select Simplified Chinese in the HUD language list");
  probe("selected");
}

void checkTouches(vcam::IHudRenderer& hud, TouchResults& results, const vcam::HudViewportLayout& layout,
                  const Json& controls) {
  results.bothMoving = false;
  results.neutral = false;
  results.killRoll = false;
  // Use rendered centers in normalized stream space. Some VCam clients omit force.
  auto point = [&](uint8_t finger, const char* control) {
    const auto center = controls.at(control).get<std::array<float, 2>>();
    return vcam::TouchPoint{.normX = center[0], .normY = center[1], .fingerId = finger, .valid = true};
  };
  vcam::TouchMessage drag{vcam::TouchEventKind::Start, {point(1, "move"), point(2, "look")}};
  hud.sendTouch(drag);
  drag.kind = vcam::TouchEventKind::Move;
  for (auto& p : drag.points) {
    p.normX += 18.f / layout.logicalWidth;
    p.normY -= 18.f / layout.logicalHeight;
  }
  hud.sendTouch(drag);
  require(eventually([&] { return results.bothMoving.load(); }), "No simultaneous dolly/strafe and crane/pan");
  require(!results.neutral.load(), "Sticks went neutral before release");
  drag.kind = vcam::TouchEventKind::End;
  hud.sendTouch(drag);
  require(eventually([&] { return results.neutral.load(); }, 250ms), "No zero-vector flush on release");

  tapHud(hud, controls.at("kill").get<std::array<float, 2>>());
  require(eventually([&] { return results.killRoll.load(); }), "High-DPI tap missed KILL ROLL");
  for (bool visible : {false, true}) {
    tapHud(hud, controls.at("toggle").get<std::array<float, 2>>());
    results.probe(hud, {{"type", "assertSticks"}, {"visible", visible}});
  }
  std::cout << std::format("[Touch] {}x{} @ {}x: two sticks, release, KILL ROLL, STICKS off/on passed\n",
                           layout.physicalWidth, layout.physicalHeight, layout.deviceScaleFactor);
}

void checkPerformance(vcam::TestPatternSource& source, vcam::IHudRenderer& hud,
                      vcam::D3D11HudCompositor& compositor, uint32_t width, uint32_t height, int frames) {
  require(source.resize(width, height), "Resize test pattern");
  resizeHud(hud, width, height);
  checkPaint(hud, source, width, height);
  vcam::MfH264Encoder encoder;
  vcam::EncoderConfig config{width, height, 60, 10'000'000, vcam::EncoderBackend::Auto};
  require(encoder.initialize(config, source.device()), "Initialize automatic H.264 encoder");
  require(encoder.isHardwareAccelerated(), "60 fps hardware benchmark needs a hardware H.264 MFT");

  std::vector<vcam::EncodedAccessUnit> output;
  output.reserve(frames);
  std::vector<double> times;
  times.reserve(frames);
  const auto firstPaint = hud.latestFrame().generation;
  auto lastPaint = firstPaint;
  const auto frameInterval = std::chrono::duration_cast<Clock::duration>(1s) / config.fps;
  const auto sessionStart = Clock::now();
  for (int i = 0; i < frames; ++i) {
    std::this_thread::sleep_until(sessionStart + i * frameInterval);
    hud.postHostMessageJson(nlohmann::json{{"type", "statePatch"}, {"version", 1},
                                           {"patch", {{"transport", {{"currentFrame", i}}}}}}.dump());
    const auto frame = source.nextFrame();
    const auto overlay = hud.latestFrame();
    lastPaint = overlay.generation;
    require(overlay.gpuTexture.Get() != nullptr, "Missing live HUD texture during encoding");
    const auto start = Clock::now();
    const auto mixed = compositor.composite(frame, overlay.gpuTexture.Get(), width, height);
    require(mixed && mixed->gpuTexture && !mixed->cpuBgraData, "Expected GPU-only composite");
    auto au = encoder.encodeFrame(*mixed, i * 10'000'000LL / config.fps, i == 0);
    times.push_back(Milliseconds(Clock::now() - start).count());
    if (au) {
      output.push_back(std::move(*au));
    }
  }
  const auto drainStart = Clock::now();
  auto tail = encoder.drain();
  const auto drainMs = Milliseconds(Clock::now() - drainStart).count();
  for (auto& au : tail) {
    output.push_back(std::move(au));
  }
  const double avg = (std::accumulate(times.begin(), times.end(), 0.0) + drainMs) / frames;
  std::ranges::sort(times);
  const double p95 = times[static_cast<size_t>(std::ceil(frames * 0.95)) - 1];
  const auto stats = encoder.inputStats();
  std::cout << std::format("[Perf] {}x{} {} frames, {}, avg {:.2f} ms (including drain), p95 {:.2f} ms, "
                           "{} AUs, {} texture readbacks\n", width, height, frames, encoder.selectedEncoderName(),
                           avg, p95, output.size(), stats.textureReadbacks) << std::flush;
  require(output.size() == static_cast<size_t>(frames), "Did not encode every composited frame");
  require(lastPaint > firstPaint, "Compositor did not consume fresh HUD paints during encoding");
  bool sps = false, pps = false, idr = false;
  for (const auto& nal : vcam::parseAnnexBNalus(output.front().annexBData)) {
    require(nal.nalSize > 1, "Empty first access-unit NAL payload");
    sps |= nal.nalType == 7;
    pps |= nal.nalType == 8;
    idr |= nal.nalType == 5;
  }
  require(sps && pps && idr, "Missing initial Annex-B SPS/PPS/IDR");
  require(stats.textureReadbacks == 0, "Hardware MFT read back a texture");
  require(avg < 15.0, "Composite and encode exceeded the 15 ms average budget for 60 fps");
  require(p95 < 1000.0 / config.fps, "Composite and encode exceeded the frame budget at p95");
}
} // namespace

void runHudE2ePerf(const char* hudDir) {
  vcam::TestPatternSource source;
  require(source.initialize(1280, 720), "Initialize D3D11 pattern source");
  TouchResults results;
  auto hud = vcam::createCefHudRenderer();
  const vcam::HudRendererConfig config{1024, 768, 60, hudDir, {}, {}};
  require(hud->initialize(config, source.device(), source.context(),
                          [&](const auto& raw) { results.receive(raw); },
                          [](const auto& log) { std::cout << log << std::endl; }), "Initialize CEF");
  require(eventually([&] { return results.ready && results.auditReady && hud->isReady(); }),
          "Offline HUD or layout probe did not start");
  auto snapshot = vcam::HudBridge{}.snapshot();
  auto& state = snapshot["state"];
  state["camera"]["focalLengthMm"] = 36.2;
  // Exercise the widest bottom action label in every layout.
  state["modifiers"]["holdLocked"] = true;
  state["connection"].update({{"clientCount", 3}, {"viewerCount", 2}, {"queuedCount", 1},
                              {"hasControl", true}, {"controlPolicy", "lock"}});
  state["modifiers"]["hold"] = true;
  state["transport"]["takeName"] = "A long production take";
  state["transport"]["isRecording"] = true;
  state["takes"] = Json::array({{{"name", "Take 001"}, {"startFrame", 0}, {"stopFrame", 300}}});
  state["bookmarks"] = Json::array({{{"id", "bm-1"}, {"name", "Wide"}, {"index", 1}, {"focalLengthMm", 35}}});
  state["viewfinder"]["language"] = "en";
  state["viewfinder"]["resolvedLanguage"] = "en";
  hud->postHostMessageJson(snapshot.dump());
  checkLanguageSelect(*hud, results);

  for (const char* lang : {"en", "zh-CN"}) {
    state["viewfinder"]["language"] = lang;
    state["viewfinder"]["resolvedLanguage"] = lang;
    hud->postHostMessageJson(snapshot.dump());
    for (const auto [width, height] : {std::pair{1024u, 768u}, {2388u, 1668u}, {1280u, 720u}, {2390u, 1170u}}) {
      resizeHud(*hud, width, height);
      const auto layout = vcam::computeHudViewportLayout(width, height);
      double previousTop = 0, previousRail = 0;
      for (double scale : {0.75, 1.0, 1.50}) {
        state["viewfinder"]["uiScale"] = scale;
        hud->postHostMessageJson(snapshot.dump());
        std::cout << std::format("[Layout][{}] {}x{} DIP, UI {:.2f}x: ", lang, layout.logicalWidth,
                                 layout.logicalHeight, scale) << std::flush;
        const auto report = results.probe(*hud, {{"type", "auditLayout"}, {"width", layout.logicalWidth},
                                                 {"height", layout.logicalHeight}, {"scale", scale}});
        const double top = report.at("topHeight"), rail = report.at("railWidth");
        require(top > previousTop && rail > previousRail, "Topbar height and rail width must grow at each scale");
        previousTop = top;
        previousRail = rail;
        std::cout << std::format("top/rail/dial {:.2f}/{:.2f}/{:.2f} px, edges L/R/actions {:.2f}/{:.2f}/{:.2f} px, "
                                 "gear status/reveal {:.2f}/{:.2f} px, center {:.2f}%, with panel min {:.2f}%\n",
                                 top, rail, report.at("dialWidth").get<double>(),
                                 report.at("left").get<double>(), report.at("right").get<double>(),
                                 report.at("actions").get<double>(), report.at("gear").get<double>(),
                                 report.at("reveal").get<double>(), report.at("clear").get<double>(),
                                 report.at("minPanelClear").get<double>());
        checkPaint(*hud, source, width, height);
        if (layout.deviceScaleFactor > 1 && scale >= 1) {
          checkTouches(*hud, results, layout, report);
        }
        if (width == 2390 && scale == 1.5 && state["viewfinder"]["language"] == "en") {
          checkLanguageSelect(*hud, results);
          hud->postHostMessageJson(snapshot.dump());
        }
      }
      results.probe(*hud, {{"type", "auditScaleSteps"}, {"width", layout.logicalWidth}, {"height", layout.logicalHeight}});
      std::cout << std::format("[Layout][{}] All 16 stepper settings passed.\n", lang);
    }
  }

  vcam::D3D11HudCompositor compositor;
  require(compositor.initialize(source.device(), source.context()), "Initialize D3D11 compositor");
  // During timing only the incoming transport frames should drive repaints.
  state["transport"]["isRecording"] = false;
  state["viewfinder"]["uiScale"] = 1.0;
  hud->postHostMessageJson(snapshot.dump());
  checkPerformance(source, *hud, compositor, 1280, 720, 180);
  checkPerformance(source, *hud, compositor, 2388, 1668, 120);
  hud->shutdown();
}
