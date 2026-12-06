#include "vcam/hud_bridge.hpp"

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

} // namespace

HudBridge::HudBridge() {
  state_ = {{"connection",
             {{"dccConnected", false},
              {"trackingActive", false},
              {"hasControl", false},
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
              {"filmbackName", "Digital"},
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
             {{"matteAspect", "off"},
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

HudBridge::Json HudBridge::viewport(uint32_t width, uint32_t height) {
  const bool phone = static_cast<double>(width) >= height * 2.05;
  return {{"type", "viewportMetrics"},
          {"width", width},
          {"height", height},
          {"deviceHint", phone ? "phone" : "desktop"},
          {"safeArea",
           {{"left", phone ? 44 : 0}, {"right", phone ? 44 : 0}, {"top", 0}, {"bottom", phone ? 18 : 0}}}};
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
  if (type == "setCameraParams") {
    auto camera = state_["camera"];
    camera.update(cmd);
    camera.erase("type");
    camera["fovDeg"] = fieldOfView(camera);
    if (cmd.contains("filmWidthMm") || cmd.contains("filmHeightMm")) {
      camera["filmbackName"] = "Custom";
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
    patch({{"joysticks",
            {{"flightMode", cmd["flightMode"]},
             {"moveSpeed", cmd["moveSpeed"]},
             {"lookSpeed", cmd["lookSpeed"]}}}});
  } else if (type == "transport") {
    return makeIpcJson(ipc::Transport{cmd["action"], cmd.value("frame", int64_t{}),
                                      cmd.value("overrideTake", std::string{})});
  } else if (type == "takeAction") {
    takeAction(cmd);
  } else if (type == "bookmarkAction") {
    bookmarkAction(cmd);
  }
  return {};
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

void HudBridge::receiveMobuState(const ipc::MobuState& m) {
  Json camera = state_["camera"];
  for (auto [key, value] : {std::pair{"focalLengthMm", m.focalLengthMm},
                            {"filmWidthMm", m.filmWidthMm},
                            {"filmHeightMm", m.filmHeightMm}}) {
    if (std::isfinite(value) && value > 0) {
      camera[key] = value;
    }
  }
  camera["fovDeg"] = m.fovDeg > 0 && m.fovDeg <= 180 ? m.fovDeg : fieldOfView(camera);
  if (std::abs(double(m.currentFrame)) > maxFrame || std::abs(double(m.startFrame)) > maxFrame ||
      std::abs(double(m.stopFrame)) > maxFrame || m.stopFrame < m.startFrame || !std::isfinite(m.fps) ||
      m.fps < 0) {
    return;
  }
  patch({{"camera", camera},
         {"connection",
          {{"dccConnected", m.connected},
           {"cameraName", m.cameraName},
           {"captureTransport", m.captureTransport},
           {"captureWidth", m.captureWidth},
           {"captureHeight", m.captureHeight}}},
         {"transport",
          {{"isPlaying", m.isPlaying},
           {"isRecording", m.isRecording},
           {"currentFrame", m.currentFrame},
           {"startFrame", m.startFrame},
           {"stopFrame", m.stopFrame},
           {"fps", m.fps},
           {"timecode", m.timecode},
           {"takeName", m.takeName}}}});
  if (!m.takeName.empty()) {
    auto takes = state_["takes"];
    Json take{{"name", m.takeName}, {"startFrame", m.startFrame}, {"stopFrame", m.stopFrame}};
    auto it = std::ranges::find_if(takes, [&](const Json& t) { return t["name"] == m.takeName; });
    if (it == takes.end()) {
      takes.push_back(take);
    } else {
      *it = take;
    }
    patch({{"takes", takes}});
  }
}

void HudBridge::setConnected(bool connected) { patch({{"connection", {{"dccConnected", connected}}}}); }

void HudBridge::applyPose(IpcPosePacket& packet, const MobuCameraPose& pose) {
  const auto& m = state_["modifiers"];
  packet.axisScale = m["axisScale"].get<decltype(packet.axisScale)>();
  packet.posCutoff = m["posCutoff"];
  packet.rotCutoff = m["rotCutoff"];
  if (m["hold"]) {
    packet.flags |= kHold;
  }
  if (m["killRoll"]) {
    packet.flags |= kKillRoll;
  }
  if (pendingZero_) {
    packet.flags |= kZeroOutPulse;
    --pendingZero_;
  }
  packet.joystickMove = move_;
  packet.joystickLook = look_;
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

void HudBridge::updateRates(double fps, double poseHz, bool hasControl, bool tracking) {
  patch(
      {{"connection",
        {{"hasControl", hasControl}, {"trackingActive", tracking}, {"streamFps", fps}, {"poseHz", poseHz}}}});
}

} // namespace vcam
