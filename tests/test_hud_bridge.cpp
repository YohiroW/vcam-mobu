#include "vcam/hud_bridge.hpp"
#include "vcam/hud_prefs.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using Json = nlohmann::json;
using vcam::HudBridge;
void require(bool ok, const char* message) {
  if (!ok) {
    throw std::runtime_error(message);
  }
}

void checkSessionSummary() {
  HudBridge bridge;
  const auto initial = bridge.snapshot().at("state").at("connection");
  require(initial.at("clientCount") == 0 && initial.at("viewerCount") == 0 &&
          initial.at("queuedCount") == 0 && initial.at("controlPolicy") == "queue", "Initial session");
  vcam::SessionSummary summary{3, 2, 1, 8, 8, vcam::ControlPolicy::Lock, vcam::QualityPolicy::FollowOperator};
  bridge.setSessionSummary(summary);
  require(bridge.takePatch().at("patch") == Json{{"connection", {{"clientCount", 3}, {"viewerCount", 2},
      {"queuedCount", 1}, {"controlPolicy", "lock"}, {"hasControl", true}}}}, "Session transition patch");
  bridge.setSessionSummary(summary);
  require(bridge.takePatch().is_null(), "Unchanged session");
}

void checkUiScale() {
  HudBridge bridge;
  require(bridge.uiScale() == 1.0, "Default UI scale");
  for (double scale : {0.75, 1.127, 1.5}) {
    require(HudBridge::validCommand({{"type", "setUiScale"}, {"scale", scale}}), "Valid UI scale");
  }
  for (double scale : {0.74, 1.51, std::numeric_limits<double>::quiet_NaN()}) {
    require(!HudBridge::validCommand({{"type", "setUiScale"}, {"scale", scale}}), "Reject invalid UI scale");
  }
  require(!HudBridge::validCommand({{"type", "setUiScale"}, {"scale", 1}, {"extra", true}}) &&
          !HudBridge::validCommand({{"type", "setUiScale"}}), "Strict scale command fields");
  bridge.setUiScale(0);
  require(bridge.uiScale() == 0.75, "Lower scale bound");
  bridge.setUiScale(2);
  require(bridge.uiScale() == 1.5, "Upper scale bound");
  require(!bridge.applyCommand({{"type", "setUiScale"}, {"scale", 1.127}}), "Scale stays in gateway");
  require(bridge.takePatch().at("patch") == Json{{"viewfinder", {{"uiScale", 1.13}}}}, "Rounded scale patch");
  bridge.receiveMobuState({});
  require(bridge.snapshot().at("state").at("viewfinder").at("uiScale") == 1.13, "DCC preserves HUD scale");
}

void checkLanguage() {
  HudBridge bridge;
  require(bridge.language() == "auto", "Default language preference");
  require(bridge.resolvedLanguage() == vcam::detectSystemLanguage(), "Default resolved language follows OS");
  for (const char* lang : {"auto", "en", "zh-CN"}) {
    require(HudBridge::validCommand({{"type", "setLanguage"}, {"language", lang}}), "Valid language command");
  }
  for (const auto& bad : {Json{{"type", "setLanguage"}, {"language", "fr"}},
                          Json{{"type", "setLanguage"}, {"language", 1}},
                          Json{{"type", "setLanguage"}, {"language", "en"}, {"extra", true}},
                          Json{{"type", "setLanguage"}}}) {
    require(!HudBridge::validCommand(bad), "Reject invalid language command");
  }
  require(!bridge.applyCommand({{"type", "setLanguage"}, {"language", "en"}}), "Language stays in gateway");
  bridge.takePatch();
  require(!bridge.applyCommand({{"type", "setLanguage"}, {"language", "zh-CN"}}), "Language stays in gateway");
  require(bridge.takePatch().at("patch") ==
              Json{{"viewfinder", {{"language", "zh-CN"}, {"resolvedLanguage", "zh-CN"}}}},
          "Language patch");
  bridge.receiveMobuState({});
  require(bridge.language() == "zh-CN" && bridge.resolvedLanguage() == "zh-CN", "DCC preserves HUD language");
  bridge.setLanguage("invalid");
  require(bridge.language() == "auto" && bridge.resolvedLanguage() == vcam::detectSystemLanguage(),
          "Invalid language normalizes to auto");
}

void checkHudPrefs() {
  namespace fs = std::filesystem;
  const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto directory = fs::temp_directory_path() / ("vcam-hud-prefs-" + std::to_string(nonce));
  require(fs::create_directory(directory), "Create isolated preference directory");
  const auto path = directory / "nested" / "hud_prefs.json";
  require(vcam::loadHudPrefs(path).uiScale == 1, "Missing preferences");
  require(vcam::saveHudPrefs(path, {0.85}), "Save initial preferences");
  require(vcam::loadHudPrefs(path).uiScale == 0.85, "Load preferences");
  require(vcam::saveHudPrefs(path, {1.346}), "Replace preferences");
  require(vcam::loadHudPrefs(path).uiScale == 1.35, "Load replacement with two decimal precision");
  require(!vcam::saveHudPrefs(path / "unwritable", {1}), "Report save failure");
  require(vcam::saveHudPrefs(path, {0.85, "zh-CN"}), "Save language preference");
  const auto zhPrefs = vcam::loadHudPrefs(path);
  require(zhPrefs.uiScale == 0.85 && zhPrefs.language == "zh-CN", "Load language preference");
  std::ofstream(path) << R"({"version":1,"uiScale":1.2})";
  const auto legacyPrefs = vcam::loadHudPrefs(path);
  require(legacyPrefs.uiScale == 1.2 && legacyPrefs.language == "auto", "Legacy prefs default language to auto");
  std::ofstream(path) << R"({"version":1,"uiScale":1.2,"language":"fr"})";
  const auto invalidLangPrefs = vcam::loadHudPrefs(path);
  require(invalidLangPrefs.uiScale == 1.2 && invalidLangPrefs.language == "auto", "Invalid language falls back to auto");
  for (const char* invalid : {"{", "null", "{}", R"({"version":2,"uiScale":1.35})",
                              R"({"version":1,"uiScale":"1.2"})", R"({"version":1,"uiScale":0.74})",
                              R"({"version":1,"uiScale":1.51})"}) {
    std::ofstream(path) << invalid;
    require(vcam::loadHudPrefs(path).uiScale == 1, "Invalid preferences use defaults");
  }
  fs::remove(path);
  fs::remove(path.parent_path());
  fs::remove(directory);
}

void checkViewports() {
  constexpr vcam::HudViewportLayout cases[] = {
      {1024, 768, 1024, 768, 1, "tablet"},
      {2048, 1536, 1024, 768, 2, "tablet"},
      {2732, 2048, 1093, 819, 2.5f, "tablet"},
      {1194, 834, 1194, 834, 1, "tablet"},
      {2388, 1668, 1194, 834, 2, "tablet"},
      {2560, 1600, 1280, 800, 2, "tablet"},
      {1280, 720, 1280, 720, 1, "desktop"},
      {1920, 1080, 1280, 720, 1.5f, "desktop"},
      {2560, 1440, 1280, 720, 2, "desktop"},
      {3840, 2160, 1280, 720, 3, "desktop"},
      {844, 390, 844, 390, 1, "phone"},
      {2390, 1170, 869, 425, 2.75f, "phone"},
      {2532, 1170, 921, 425, 2.75f, "phone"},
      {1920, 888, 960, 444, 2, "phone"},
      {1280, 590, 853, 393, 1.5f, "phone"},
      {1584, 960, 1584, 960, 1, "tablet"},
      {1585, 960, 1268, 768, 1.25f, "desktop"},
      {1754, 900, 1754, 900, 1, "desktop"},
      {1755, 900, 780, 400, 2.25f, "phone"},
  };
  for (const auto& expected : cases) {
    const auto layout = vcam::computeHudViewportLayout(expected.physicalWidth, expected.physicalHeight);
    const Json metrics{{"type", "viewportMetrics"}, {"width", expected.logicalWidth},
                       {"height", expected.logicalHeight}, {"deviceHint", expected.deviceHint},
                       {"safeArea", {{"left", 0}, {"right", 0}, {"top", 0}, {"bottom", 0}}}};
    const bool matches = layout.physicalWidth == expected.physicalWidth &&
        layout.physicalHeight == expected.physicalHeight && layout.deviceScaleFactor == expected.deviceScaleFactor &&
        layout.logicalWidth == expected.logicalWidth && layout.logicalHeight == expected.logicalHeight &&
        layout.deviceHint == expected.deviceHint && layout.safeLeft == expected.safeLeft &&
        layout.safeRight == expected.safeRight && layout.safeTop == expected.safeTop &&
        layout.safeBottom == expected.safeBottom;
    if (!matches || HudBridge::viewport(expected.physicalWidth, expected.physicalHeight) != metrics) {
      throw std::runtime_error("Viewport mismatch at " + std::to_string(expected.physicalWidth) + "x" +
                               std::to_string(expected.physicalHeight));
    }
  }
}
} // namespace

int main() try {
  HudBridge bridge;
  const auto initial = bridge.snapshot();
  require(initial["state"].size() == 10 && initial["version"] == 1, "Complete initial snapshot");
  checkViewports();
  checkSessionSummary();
  checkUiScale();
  checkLanguage();
  checkHudPrefs();
  for (
      const char* bad :
      {R"({"type":"hudReady","version":2})", R"({"type":"requestState","stale":true})",
       R"({"type":"setCameraParams","focusDistanceCm":0})",
       R"({"type":"setModifiers","axisScale":[1,2,3,4]})", R"({"type":"setModifiers","killRoll":1})",
       R"({"type":"transport","action":"goto_frame"})",
       R"({"type":"transport","action":"goto_frame","frame":9007199254740992})",
       R"({"type":"bookmarkAction","action":"step","delta":0})",
       R"({"type":"requestStringPrompt","requestId":32768,"title":"","defaultValue":""})",
       R"({"type":"joystickInput","move":[0,1,2],"look":[0,0],"moveSpeed":1,"lookSpeed":1,"flightMode":"planar"})"}) {
    require(!HudBridge::validCommand(Json::parse(bad)), bad);
  }

  vcam::ipc::MobuState mobu;
  mobu.connected = true;
  mobu.takeName = "Take 01";
  mobu.takes = {{"Take 01", 0, 150}};
  mobu.stopFrame = 150;
  mobu.focalLengthMm = 50;
  mobu.filmWidthMm = 36;
  bridge.receiveMobuState(mobu);
  auto ipc = bridge.applyCommand({{"type", "setCameraParams"}, {"focusDistanceCm", 425}});
  require(ipc && (*ipc)["focusDistance"] == 425 && (*ipc)["focalLengthMm"] == 50 &&
              (*ipc)["filmWidthMm"] == 36 && (*ipc)["filmHeightMm"] == 13.5,
          "Sparse camera merge and cm mapping");
  auto dirty = bridge.takePatch();
  require(dirty["patch"]["camera"]["focusDistanceCm"] == 425 && dirty["version"] == 1 &&
              !dirty["patch"]["camera"].contains("focusDistance") && bridge.takePatch().is_null(),
          "Consume ordered patch");
  ipc = bridge.applyCommand(
      {{"type", "setModifiers"}, {"hold", true}, {"axisScale", {2, 3, 4}}, {"zeroOut", true}});
  require(ipc && (*ipc)["zeroOut"] == true && (*ipc)["axisScale"][1] == 3, "Complete IPC modifiers");
  ipc = bridge.applyCommand({{"type", "setModifiers"}, {"killRoll", true}, {"posCutoff", 1.25}});
  require(ipc && (*ipc)["hold"] == true && (*ipc)["zeroOut"] == false, "Retain hold without repeating zero");
  Json stick{{"type", "joystickInput"},     {"move", {0.5, 1, -1}}, {"look", {0, -0.5}},
             {"flightMode", "localFlight"}, {"moveSpeed", 2},       {"lookSpeed", 3}};
  require(HudBridge::validCommand(stick), "Accept joystick command");
  ipc = bridge.applyCommand(stick);
  require(ipc && (*ipc)["type"] == "setJoystickConfig" && (*ipc)["localFlight"] &&
              (*ipc)["moveSpeed"] == 2 && (*ipc)["lookSpeed"] == 3 && bridge.hasActiveJoystick(),
          "Connected joystick config routed once");
  require(!bridge.applyCommand(stick), "Stick movement with unchanged config stays on UDP");
  bridge.queueZeroPulse();
  vcam::IpcPosePacket pose;
  bridge.applyJoystickOnlyPose(pose);
  constexpr std::array<float, 16> identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  require(pose.mobuOpticalColMajor == identity && pose.ueMatrixRowMajor == identity,
          "Joystick before first tracking frame supplies identity matrices");
  pose.flags = 0;
  pose.mobuOpticalColMajor[12] = 140;
  bridge.queueZeroPulse();
  bridge.applyPose(pose, {});
  require(pose.flags == (vcam::kLocalFlight | vcam::kZeroOutPulse) && pose.axisScale == std::array{1.f, 1.f, 1.f} &&
              pose.posCutoff == 0 && pose.rotCutoff == 0 && pose.joystickLook[1] == -0.5 && pose.joystickMove[2] == -1,
          "Connected TCP owns modifiers; sticks and fallback zero remain on UDP");
  bridge.applyJoystickOnlyPose(pose);
  require(pose.flags == (vcam::kHasControl | vcam::kLocalFlight) && pose.timestampSec == vcam::kJoystickOnlyTimestamp &&
              pose.joystickMove[2] == -1 && pose.mobuOpticalColMajor[12] == 140,
          "Synthetic control packet repeats last tracking matrix");
  bridge.resetInput();
  pose = {};
  bridge.applyPose(pose, {});
  require(!bridge.hasActiveJoystick() && !(pose.flags & vcam::kZeroOutPulse) && pose.joystickMove[2] == 0 && pose.joystickLook[1] == 0,
          "Disconnect neutralizes sticks and recenter edge");
  ipc = bridge.applyCommand(
      {{"type", "transport"}, {"action", "goto_frame"}, {"frame", -25}, {"overrideTake", "Take 01"}});
  require(ipc && (*ipc)["frame"] == -25 && (*ipc)["overrideTake"] == "Take 01", "Transport IPC mapping");

  const Json createTake{{"type", "takeAction"}, {"action", "create"}, {"name", "New Take"}};
  const Json saveMark{{"type", "bookmarkAction"}, {"action", "save"}, {"name", "Before"}};
  ipc = bridge.applyCommand(createTake);
  require(ipc && *ipc == createTake, "Connected take command goes to MotionBuilder");
  ipc = bridge.applyCommand(saveMark);
  require(ipc && (*ipc)["type"] == "bookmarkAction" && (*ipc)["name"] == "Before" &&
              bridge.snapshot()["state"]["bookmarks"].empty(), "Bookmark waits for evaluated MotionBuilder state");
  bridge.setConnected(false);
  pose = {};
  bridge.applyPose(pose, {});
  require(pose.flags == (vcam::kHold | vcam::kKillRoll | vcam::kLocalFlight) &&
              pose.axisScale == std::array{2.f, 3.f, 4.f} && pose.posCutoff == 1.25, "UDP-only modifier fallback");
  require(!bridge.applyCommand(createTake) && !bridge.applyCommand(saveMark), "Standalone commands run locally");
  bridge.applyCommand({{"type", "setCameraParams"}, {"focalLengthMm", 80}});
  bridge.applyCommand({{"type", "bookmarkAction"}, {"action", "recall"}, {"id", "bm-1"}});
  auto state = bridge.snapshot()["state"];
  require(state["takes"].size() == 2 && state["transport"]["takeName"] == "New Take" &&
              state["camera"]["focalLengthMm"] == 50,
          "Preview take and bookmark recall");
  bridge.applyCommand({{"type", "bookmarkAction"}, {"action", "delete"}, {"id", "bm-1"}});
  auto patch = bridge.takePatch()["patch"];
  require(patch["bookmarks"].empty() && patch.contains("activeBookmarkId") &&
              patch["activeBookmarkId"].is_null(),
          "Explicit selection clear");

  mobu.cameraName = "Bound VCam";
  mobu.filmHeightMm = 24;
  mobu.focusDistance = 120;
  mobu.aperture = 8;
  mobu.axisScale = {3, 2, 1};
  mobu.posCutoff = 0.5f;
  mobu.rotCutoff = 1.25f;
  mobu.killRoll = true;
  mobu.localFlight = true;
  mobu.lookSpeed = 2;
  mobu.moveSpeed = 4;
  mobu.isLooping = true;
  mobu.positionCm = {20, 10, -15};
  mobu.panDeg = 30;
  mobu.tiltDeg = -10;
  mobu.rollDeg = 5;
  mobu.takes.push_back({"Pickup", -20, 65});
  mobu.bookmarks = {{"bm-7", 7, "Medium", 65}};
  mobu.activeBookmarkId = "bm-7";
  bridge.receiveMobuState(mobu);
  bridge.applyPose(pose, {});
  state = bridge.snapshot()["state"];
  require(state["camera"]["filmbackName"] == "Full Frame" && state["camera"]["focusDistanceCm"] == 120 &&
              state["camera"]["aperture"] == 8, "Evaluated lens and filmback");
  require(state["modifiers"] == Json{{"axisScale", {3, 2, 1}}, {"posCutoff", 0.5}, {"rotCutoff", 1.25},
              {"killRoll", true}, {"hold", false}, {"holdLocked", false}} &&
              bridge.takePatch()["patch"]["modifiers"]["holdLocked"] == false, "Artist edits and clutch release");
  require(state["joysticks"]["flightMode"] == "localFlight" && state["joysticks"]["moveSpeed"] == 4 &&
              state["joysticks"]["lookSpeed"] == 2 && state["transport"]["isLooping"], "Joystick config and loop");
  require(state["pose"] == Json{{"positionCm", {20, 10, -15}}, {"panDeg", 30}, {"tiltDeg", -10}, {"rollDeg", 5}},
          "Raw phone pose cannot overwrite a bound camera report");
  require(state["takes"] == Json(mobu.takes) && state["bookmarks"] == Json::array({
              {{"id", "bm-7"}, {"index", 7}, {"name", "Medium"}, {"focalLengthMm", 65}}}) &&
              state["activeBookmarkId"] == "bm-7", "Complete DCC collections");
  bridge.setConnected(false);
  bridge.applyCommand({{"type", "bookmarkAction"}, {"action", "recall"}, {"id", "bm-7"}});
  require(bridge.snapshot()["state"]["camera"]["focalLengthMm"] == 65, "Offline recall of last DCC bookmark");
  mobu.bookmarks.clear();
  mobu.activeBookmarkId.clear();
  mobu.filmHeightMm = 17;
  bridge.receiveMobuState(mobu);
  patch = bridge.takePatch()["patch"];
  require(patch.contains("activeBookmarkId") && patch["activeBookmarkId"].is_null() && patch["bookmarks"].empty() &&
              patch["camera"]["filmbackName"] == "Custom", "DCC clears selection and reports custom filmback");
  bridge.receiveMobuState(mobu, false);
  vcam::MobuCameraPose raw;
  raw.positionCm = {9, 8, 7};
  bridge.applyPose(pose, raw);
  require(bridge.snapshot()["state"]["pose"]["positionCm"] == raw.positionCm,
          "Legacy DCC with a bound camera and no evaluated pose retains phone preview");
  return 0;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
}
