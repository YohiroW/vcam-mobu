#include "vcam/hud_bridge.hpp"
#include "vcam/hud_prefs.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace vcam {
namespace {
using Json = nlohmann::json;
using Keys = std::initializer_list<std::string_view>;
constexpr double maxFrame = 9007199254740991.0;

bool fields(const Json& cmd, Keys required = {}, Keys optional = {}) {
  for (auto key : required) {
    if (!cmd.contains(key)) {
      return false;
    }
  }
  for (const auto& item : cmd.items()) {
    if (item.key() != "type" && std::ranges::find(required, item.key()) == required.end() &&
        std::ranges::find(optional, item.key()) == optional.end()) {
      return false;
    }
  }
  return true;
}

bool number(const Json& value, double low, double high = std::numeric_limits<double>::max()) {
  if (!value.is_number()) {
    return false;
  }
  const double n = value.get<double>();
  return n >= low && n <= high;
}

bool integer(const Json& value, double low, double high) {
  return number(value, low, high) && std::trunc(value.get<double>()) == value.get<double>();
}

bool vectorIn(const Json& value, size_t size, double low, double high) {
  return value.is_array() && value.size() == size &&
         std::ranges::all_of(value, [&](const Json& n) { return number(n, low, high); });
}

bool oneOf(const Json& value, Keys values) {
  return value.is_string() && std::ranges::find(values, value.get_ref<const std::string&>()) != values.end();
}

double fieldOfView(const Json& camera) {
  return 2 *
         std::atan2(camera.at("filmWidthMm").get<double>() / 2, camera.at("focalLengthMm").get<double>()) *
         180 / std::numbers::pi;
}

const char* filmbackName(double width, double height) {
  struct Sensor { double width, height; const char* name; };
  constexpr Sensor sensors[] = {{24, 13.5, "16:9 Digital"}, {36, 24, "Full Frame"},
      {24.89, 18.66, "Super 35"}, {36.7, 25.54, "ARRI Alexa LF"},
      {40.96, 21.6, "RED V-Raptor VV"}, {10.26, 7.49, "16mm"}};
  for (const auto& sensor : sensors) {
    if (std::abs(sensor.width - width) < 0.01 && std::abs(sensor.height - height) < 0.01) {
      return sensor.name;
    }
  }
  return "Custom";
}

} // namespace

HudBridge::HudBridge() {
  state_ = {{"connection",
             {{"dccConnected", false},
              {"trackingActive", false},
              {"hasControl", false},
              {"clientCount", 0},
              {"viewerCount", 0},
              {"queuedCount", 0},
              {"controlPolicy", "queue"},
              {"streamFps", 0},
              {"poseHz", 0},
              {"cameraName", ""},
              {"captureTransport", ""},
              {"captureWidth", 0},
              {"captureHeight", 0}}},
            {"camera",
             {{"focalLengthMm", 35},
              {"filmWidthMm", 24},
              {"filmHeightMm", 13.5},
              {"filmbackName", "16:9 Digital"},
              {"focusDistanceCm", 250},
              {"aperture", 2.8}}},
            {"pose", {{"panDeg", 0}, {"tiltDeg", 0}, {"rollDeg", 0}, {"positionCm", {0, 0, 0}}}},
            {"modifiers",
             {{"axisScale", {1, 1, 1}},
              {"posCutoff", 0},
              {"rotCutoff", 0},
              {"killRoll", false},
              {"hold", false},
              {"holdLocked", false}}},
            {"joysticks",
             {{"visible", true},
              {"flightMode", "planar"},
              {"moveSpeed", 1},
              {"lookSpeed", 1},
              {"invertPan", false},
              {"invertTilt", false}}},
            {"transport",
             {{"isPlaying", false},
              {"isRecording", false},
              {"isLooping", false},
              {"currentFrame", 0},
              {"startFrame", 0},
              {"stopFrame", 300},
              {"fps", 24},
              {"timecode", "00:00:00:00"},
              {"takeName", ""}}},
            {"takes", Json::array()},
            {"bookmarks", Json::array()},
            {"activeBookmarkId", nullptr},
            {"viewfinder",
             {{"uiScale", 1.0},
              {"language", "auto"},
              {"resolvedLanguage", resolveHudLanguage("auto")},
              {"matteAspect", "off"},
              {"matteOpacity", 0.75},
              {"guide", "off"},
              {"reticle", "brackets"},
              {"tallyBorder", true}}}};
  state_["camera"]["fovDeg"] = fieldOfView(state_["camera"]);
}

bool HudBridge::validCommand(const Json& cmd) {
  if (!cmd.is_object() || !cmd.contains("type") || !cmd["type"].is_string()) {
    return false;
  }
  const auto& type = cmd["type"];
  if (type == "hudReady") {
    return fields(cmd, {"version"}) && cmd["version"] == 1;
  }
  if (type == "requestState") {
    return fields(cmd);
  }
  if (type == "setHudVisibility") {
    return fields(cmd, {"hidden"}) && cmd["hidden"].is_boolean();
  }
  if (type == "setUiScale") {
    return fields(cmd, {"scale"}) && number(cmd["scale"], 0.75, 1.5);
  }
  if (type == "setLanguage") {
    return fields(cmd, {"language"}) && oneOf(cmd["language"], {"auto", "en", "zh-CN"});
  }
  if (type == "requestStringPrompt") {
    return fields(cmd, {"requestId", "title", "defaultValue"}) && integer(cmd["requestId"], -32768, 32767) &&
           cmd["title"].is_string() && cmd["defaultValue"].is_string();
  }
  if (type == "setCameraParams") {
    if (!fields(cmd, {}, {"focalLengthMm", "filmWidthMm", "filmHeightMm", "focusDistanceCm", "aperture"})) {
      return false;
    }
    for (const auto& [key, value] : cmd.items()) {
      if (key != "type" && !number(value, std::numeric_limits<double>::denorm_min())) {
        return false;
      }
    }
    return true;
  }
  if (type == "setModifiers") {
    if (!fields(cmd, {}, {"axisScale", "posCutoff", "rotCutoff", "killRoll", "hold", "zeroOut"})) {
      return false;
    }
    for (auto key : {"killRoll", "hold", "zeroOut"}) {
      if (cmd.contains(key) && !cmd[key].is_boolean()) {
        return false;
      }
    }
    return (!cmd.contains("axisScale") || vectorIn(cmd["axisScale"], 3, 0.1, 10)) &&
           (!cmd.contains("posCutoff") || number(cmd["posCutoff"], 0)) &&
           (!cmd.contains("rotCutoff") || number(cmd["rotCutoff"], 0));
  }
  if (type == "joystickInput") {
    return fields(cmd, {"move", "look", "flightMode", "moveSpeed", "lookSpeed"}) &&
           vectorIn(cmd["move"], 3, -1, 1) && vectorIn(cmd["look"], 2, -1, 1) &&
           oneOf(cmd["flightMode"], {"planar", "localFlight"}) && number(cmd["moveSpeed"], 0.1, 5) &&
           number(cmd["lookSpeed"], 0.1, 5);
  }
  if (type == "transport") {
    return fields(cmd, {"action"}, {"frame", "overrideTake"}) &&
           oneOf(cmd["action"], {"play", "pause", "stop", "record", "goto_start", "goto_end", "goto_frame",
                                 "step_back", "step_forward", "toggle_loop"}) &&
           (cmd["action"] != "goto_frame" || cmd.contains("frame")) &&
           (!cmd.contains("frame") || integer(cmd["frame"], -maxFrame, maxFrame)) &&
           (!cmd.contains("overrideTake") || cmd["overrideTake"].is_string());
  }
  if (type == "takeAction") {
    return fields(cmd, {"action", "name"}) && oneOf(cmd["action"], {"create", "select"}) &&
           cmd["name"].is_string();
  }
  if (type == "bookmarkAction" && cmd.contains("action")) {
    if (cmd["action"] == "save") {
      return fields(cmd, {"action"}, {"name"}) && (!cmd.contains("name") || cmd["name"].is_string());
    }
    if (cmd["action"] == "step") {
      return fields(cmd, {"action", "delta"}) && (cmd["delta"] == 1 || cmd["delta"] == -1);
    }
    return fields(cmd, {"action", "id"}) && oneOf(cmd["action"], {"delete", "recall"}) &&
           cmd["id"].is_string();
  }
  return false;
}

HudViewportLayout computeHudViewportLayout(uint32_t physicalWidth, uint32_t physicalHeight) {
  HudViewportLayout layout{physicalWidth, physicalHeight, 1, 1, 1.f, "desktop"};
  const double aspect = double(physicalWidth) / std::max(1u, physicalHeight);
  const auto scaleForHeight = [physicalHeight](double targetHeight) {
    const double quarterSteps = std::round(4.0 * physicalHeight / targetHeight);
    return static_cast<float>(std::clamp(quarterSteps / 4.0, 1.0, 3.0));
  };
  if (aspect <= 1.65) {
    layout.deviceHint = "tablet";
    if (physicalHeight > 960) {
      layout.deviceScaleFactor = scaleForHeight(800);
    }
  } else if (aspect >= 1.95) {
    layout.deviceHint = "phone";
    layout.deviceScaleFactor = scaleForHeight(420);
  } else if (physicalHeight > 900) {
    layout.deviceScaleFactor = scaleForHeight(720);
  }

  const auto toDip = [scale = double(layout.deviceScaleFactor)](uint32_t pixels) {
    return std::max(1u, static_cast<uint32_t>(std::llround(pixels / scale)));
  };
  layout.logicalWidth = toDip(physicalWidth);
  layout.logicalHeight = toDip(physicalHeight);
  return layout;
}

HudBridge::Json HudBridge::viewport(uint32_t width, uint32_t height) {
  const auto layout = computeHudViewportLayout(width, height);
  return {{"type", "viewportMetrics"},
          {"width", layout.logicalWidth},
          {"height", layout.logicalHeight},
          {"deviceHint", layout.deviceHint},
          {"safeArea", {{"left", layout.safeLeft}, {"right", layout.safeRight},
                        {"top", layout.safeTop}, {"bottom", layout.safeBottom}}}};
}

HudBridge::Json HudBridge::snapshot() const {
  return {{"type", "stateSnapshot"}, {"version", 1}, {"state", state_}};
}

void HudBridge::patch(const Json& changes) {
  // merge_patch would delete an explicitly cleared activeBookmarkId.
  for (const auto& [section, value] : changes.items()) {
    if (value.is_object()) {
      for (const auto& [field, item] : value.items()) {
        if (state_[section][field] != item) {
          state_[section][field] = dirty_[section][field] = item;
        }
      }
    } else if (state_[section] != value) {
      state_[section] = dirty_[section] = value;
    }
  }
}

HudBridge::Json HudBridge::takePatch() {
  if (dirty_.empty()) {
    return nullptr;
  }
  Json message{{"type", "statePatch"}, {"version", 1}, {"patch", std::move(dirty_)}};
  dirty_ = Json::object();
  return message;
}

std::optional<HudBridge::Json> HudBridge::applyCommand(const Json& cmd) {
  const auto& type = cmd.at("type");
  if (type == "setUiScale") {
    setUiScale(cmd["scale"]);
    return std::nullopt;
  }
  if (type == "setLanguage") {
    setLanguage(cmd["language"].get_ref<const std::string&>());
    return std::nullopt;
  }
  const bool connected = state_["connection"]["dccConnected"];
  if (type == "setCameraParams") {
    auto camera = state_["camera"];
    camera.update(cmd);
    camera.erase("type");
    camera["fovDeg"] = fieldOfView(camera);
    if (cmd.contains("filmWidthMm") || cmd.contains("filmHeightMm")) {
      camera["filmbackName"] = filmbackName(camera["filmWidthMm"], camera["filmHeightMm"]);
    }
    patch({{"camera", camera}});
    return makeIpcJson(ipc::SetCameraParams{camera["focalLengthMm"], camera["filmWidthMm"],
                                            camera["filmHeightMm"], camera["focusDistanceCm"],
                                            camera["aperture"]});
  }
  if (type == "setModifiers") {
    auto modifiers = cmd;
    modifiers.erase("type");
    modifiers.erase("zeroOut");
    for (auto key : {"posCutoff", "rotCutoff"}) {
      if (modifiers.contains(key)) {
        modifiers[key] = std::min(modifiers[key].get<double>(), double(std::numeric_limits<float>::max()));
      }
    }
    patch({{"modifiers", modifiers}});
    const auto& m = state_["modifiers"];
    return makeIpcJson(ipc::SetModifiers{m["axisScale"], m["posCutoff"], m["rotCutoff"], m["killRoll"],
                                         m["hold"], cmd.value("zeroOut", false)});
  }
  if (type == "joystickInput") {
    move_ = cmd["move"].get<decltype(move_)>();
    look_ = cmd["look"].get<decltype(look_)>();
    const auto& sticks = state_["joysticks"];
    const bool changed = sticks["flightMode"] != cmd["flightMode"] ||
        sticks["moveSpeed"].get<float>() != cmd["moveSpeed"].get<float>() ||
        sticks["lookSpeed"].get<float>() != cmd["lookSpeed"].get<float>();
    if (changed) {
      patch({{"joysticks", {{"flightMode", cmd["flightMode"]}, {"moveSpeed", cmd["moveSpeed"]},
                            {"lookSpeed", cmd["lookSpeed"]}}}});
      if (connected) {
        return makeIpcJson(ipc::SetJoystickConfig{cmd["flightMode"] == "localFlight",
                                                   cmd["moveSpeed"], cmd["lookSpeed"]});
      }
    }
  } else if (type == "transport") {
    return makeIpcJson(ipc::Transport{cmd["action"], cmd.value("frame", int64_t{}),
                                      cmd.value("overrideTake", std::string{})});
  } else if (type == "takeAction") {
    if (connected) {
      return makeIpcJson(ipc::TakeAction{cmd["action"], cmd["name"]});
    }
    takeAction(cmd);
  } else if (type == "bookmarkAction") {
    if (connected) {
      return makeIpcJson(ipc::BookmarkAction{cmd["action"], cmd.value("id", ""), cmd.value("name", ""),
                                              cmd.value("delta", 0)});
    }
    bookmarkAction(cmd);
  }
  return {};
}

void HudBridge::setUiScale(double scale) {
  patch({{"viewfinder", {{"uiScale", clampHudUiScale(scale)}}}});
}

double HudBridge::uiScale() const {
  return state_.at("viewfinder").at("uiScale");
}

void HudBridge::setLanguage(std::string_view language) {
  const std::string normalized = normalizeHudLanguage(language);
  const std::string resolved = resolveHudLanguage(normalized);
  patch({{"viewfinder", {{"language", normalized}, {"resolvedLanguage", resolved}}}});
}

std::string HudBridge::language() const {
  return state_.at("viewfinder").at("language");
}

std::string HudBridge::resolvedLanguage() const {
  return state_.at("viewfinder").at("resolvedLanguage");
}

void HudBridge::takeAction(const Json& cmd) {
  auto takes = state_["takes"];
  const auto it = std::ranges::find_if(takes, [&](const Json& t) { return t["name"] == cmd["name"]; });
  Json take;
  if (it != takes.end()) {
    take = *it;
  } else if (cmd["action"] == "create") {
    take = {{"name", cmd["name"]},
            {"startFrame", state_["transport"]["startFrame"]},
            {"stopFrame", state_["transport"]["stopFrame"]}};
    takes.push_back(take);
  } else {
    return;
  }
  patch({{"takes", takes},
         {"transport",
          {{"takeName", take["name"]},
           {"currentFrame", take["startFrame"]},
           {"startFrame", take["startFrame"]},
           {"stopFrame", take["stopFrame"]}}}});
}

void HudBridge::bookmarkAction(const Json& cmd) {
  auto marks = state_["bookmarks"];
  const auto& action = cmd["action"];
  if (action == "save") {
    const auto number = std::to_string(++bookmarkSequence_);
    const auto id = "bm-" + number;
    marks.push_back({{"id", id},
                     {"index", bookmarkSequence_},
                     {"name", cmd.value("name", "Bookmark " + number)},
                     {"focalLengthMm", state_["camera"]["focalLengthMm"]}});
    bookmarkValues_[id] = {{"camera", state_["camera"]}, {"pose", state_["pose"]}, {"activeBookmarkId", id}};
    patch({{"bookmarks", marks}, {"activeBookmarkId", id}});
    return;
  }
  if (marks.empty()) {
    return;
  }
  const Json selected = action == "step" ? state_["activeBookmarkId"] : cmd["id"];
  auto it = std::ranges::find_if(marks, [&](const Json& m) { return m["id"] == selected; });
  if (action == "step") {
    const auto count = static_cast<int64_t>(marks.size());
    const int delta = cmd["delta"];
    const int64_t base = it == marks.end() ? (delta < 0 ? 0 : -1) : it - marks.begin();
    it = marks.begin() + (base + delta + count) % count;
  }
  if (it == marks.end()) {
    return;
  }
  const std::string id = (*it)["id"];
  if (action == "delete") {
    bookmarkValues_.erase(id);
    marks.erase(it);
    patch({{"bookmarks", marks}});
    if (state_["activeBookmarkId"] == id) {
      patch({{"activeBookmarkId", nullptr}});
    }
  } else {
    patch(bookmarkValues_.at(id));
  }
}

void HudBridge::receiveMobuState(const ipc::MobuState& m, bool hasCameraPose) {
  Json camera = state_["camera"];
  for (auto [key, value] : {std::pair{"focalLengthMm", m.focalLengthMm},
                            {"filmWidthMm", m.filmWidthMm},
                            {"filmHeightMm", m.filmHeightMm},
                            {"focusDistanceCm", m.focusDistance}, {"aperture", m.aperture}}) {
    if (std::isfinite(value) && value > 0) {
      camera[key] = value;
    }
  }
  camera["fovDeg"] = m.fovDeg > 0 && m.fovDeg <= 180 ? m.fovDeg : fieldOfView(camera);
  camera["filmbackName"] = filmbackName(camera["filmWidthMm"], camera["filmHeightMm"]);
  if (std::abs(double(m.currentFrame)) > maxFrame || std::abs(double(m.startFrame)) > maxFrame ||
      std::abs(double(m.stopFrame)) > maxFrame || m.stopFrame < m.startFrame || !std::isfinite(m.fps) ||
      m.fps < 0) {
    return;
  }
  const bool releasedHold = state_["modifiers"]["hold"] && !m.hold;
  hasEvaluatedPose_ = hasCameraPose && m.connected && !m.cameraName.empty();
  if (hasCameraPose) {
    patch({{"pose", {{"panDeg", m.panDeg}, {"tiltDeg", m.tiltDeg}, {"rollDeg", m.rollDeg},
                      {"positionCm", m.positionCm}}}});
  }
  bookmarkValues_.clear();
  reportedBookmarks_ = m.bookmarks;
  Json bookmarks = Json::array();
  for (const auto& b : m.bookmarks) {
    bookmarks.push_back({{"id", b.id}, {"index", b.index}, {"name", b.name}, {"focalLengthMm", b.focalLengthMm}});
  }
  patch({{"camera", camera}, {"takes", m.takes}, {"bookmarks", bookmarks},
         {"activeBookmarkId", m.activeBookmarkId.empty() ? Json(nullptr) : Json(m.activeBookmarkId)},
         {"modifiers", {{"axisScale", m.axisScale}, {"posCutoff", m.posCutoff}, {"rotCutoff", m.rotCutoff},
                        {"killRoll", m.killRoll}, {"hold", m.hold}}},
         {"joysticks", {{"flightMode", m.localFlight ? "localFlight" : "planar"},
                        {"moveSpeed", m.moveSpeed}, {"lookSpeed", m.lookSpeed}}},
         {"connection",
          {{"dccConnected", m.connected},
           {"cameraName", m.cameraName},
           {"captureTransport", m.captureTransport},
           {"captureWidth", m.captureWidth},
           {"captureHeight", m.captureHeight}}},
         {"transport",
          {{"isPlaying", m.isPlaying},
           {"isRecording", m.isRecording},
           {"isLooping", m.isLooping},
           {"currentFrame", m.currentFrame},
           {"startFrame", m.startFrame},
           {"stopFrame", m.stopFrame},
           {"fps", m.fps},
           {"timecode", m.timecode},
           {"takeName", m.takeName}}}});
  if (releasedHold) {
    // The latch lives in the HUD. Explicitly release it even if our cached value is already false.
    state_["modifiers"]["holdLocked"] = dirty_["modifiers"]["holdLocked"] = false;
  }
}

void HudBridge::setSessionSummary(const SessionSummary& summary) {
  patch({{"connection", {{"clientCount", summary.connectedClients}, {"viewerCount", summary.viewerCount},
                         {"queuedCount", summary.queuedCount}, {"controlPolicy", toString(summary.controlPolicy)},
                         {"hasControl", summary.operatorId.has_value()}}}});
}

void HudBridge::setConnected(bool connected) {
  if (!connected && state_["connection"]["dccConnected"] == true) {
    // Keep the last scene usable in standalone preview, including recall of its bookmarks.
    for (const auto& b : reportedBookmarks_) {
      bookmarkSequence_ = std::max(bookmarkSequence_, b.index);
      Json camera{{"focalLengthMm", b.focalLengthMm}, {"filmWidthMm", b.filmWidthMm},
                  {"filmHeightMm", b.filmHeightMm}, {"aperture", b.aperture}, {"focusDistanceCm", b.focusDistance},
                  {"filmbackName", filmbackName(b.filmWidthMm, b.filmHeightMm)}};
      camera["fovDeg"] = fieldOfView(camera);
      bookmarkValues_[b.id] = {{"camera", camera}, {"activeBookmarkId", b.id},
          {"pose", {{"positionCm", b.positionCm}, {"panDeg", b.eulerDeg[0]},
                    {"tiltDeg", b.eulerDeg[1]}, {"rollDeg", b.eulerDeg[2]}}}};
    }
    reportedBookmarks_.clear();
  }
  patch({{"connection", {{"dccConnected", connected}}}});
  if (!connected) {
    hasEvaluatedPose_ = false;
    patch({{"connection", {{"cameraName", ""}}}});
  }
}

bool HudBridge::hasActiveJoystick() const noexcept {
  return move_ != std::array<float, 3>{} || look_ != std::array<float, 2>{};
}

void HudBridge::applyJoystickOnlyPose(IpcPosePacket& packet) {
  packet.ueMatrixRowMajor = lastUeMatrix_;
  packet.mobuOpticalColMajor = lastOpticalMatrix_;
  packet.timestampSec = kJoystickOnlyTimestamp;
  packet.flags = kHasControl;
  applyControls(packet);
}

void HudBridge::applyControls(IpcPosePacket& packet) {
  const auto& m = state_["modifiers"];
  packet.flags &= kHasControl;
  if (state_["connection"]["dccConnected"]) {
    packet.axisScale = {1, 1, 1};
    packet.posCutoff = packet.rotCutoff = 0;
  } else {
    packet.axisScale = m["axisScale"].get<decltype(packet.axisScale)>();
    packet.posCutoff = m["posCutoff"];
    packet.rotCutoff = m["rotCutoff"];
    if (m["hold"]) {
      packet.flags |= kHold;
    }
    if (m["killRoll"]) {
      packet.flags |= kKillRoll;
    }
  }
  if (state_["joysticks"]["flightMode"] == "localFlight") {
    packet.flags |= kLocalFlight;
  }
  if (pendingZero_) {
    packet.flags |= kZeroOutPulse;
    --pendingZero_;
  }
  packet.joystickMove = move_;
  packet.joystickLook = look_;
}

void HudBridge::applyPose(IpcPosePacket& packet, const MobuCameraPose& pose) {
  lastUeMatrix_ = packet.ueMatrixRowMajor;
  lastOpticalMatrix_ = packet.mobuOpticalColMajor;
  applyControls(packet);
  if (hasEvaluatedPose_) {
    return;
  }
  if (std::ranges::all_of(pose.positionCm, [](float n) { return std::isfinite(n); }) &&
      std::ranges::all_of(pose.eulerDegXYZ, [](float n) { return std::isfinite(n); })) {
    patch({{"pose",
            {{"positionCm", pose.positionCm},
             {"panDeg", pose.eulerDegXYZ[1]},
             {"tiltDeg", pose.eulerDegXYZ[0]},
             {"rollDeg", pose.eulerDegXYZ[2]}}}});
  }
}

void HudBridge::resetInput() {
  move_ = {};
  look_ = {};
  pendingZero_ = 0;
}

void HudBridge::updateRates(double fps, double poseHz, bool tracking) {
  patch({{"connection", {{"trackingActive", tracking}, {"streamFps", fps}, {"poseHz", poseHz}}}});
}

} // namespace vcam
