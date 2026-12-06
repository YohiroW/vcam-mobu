#include "vcam/hud_bridge.hpp"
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
} // namespace

int main() try {
  HudBridge bridge;
  const auto initial = bridge.snapshot();
  require(initial["state"].size() == 10 && initial["version"] == 1, "Complete initial snapshot");
  require(HudBridge::viewport(844, 390)["safeArea"]["bottom"] == 18 &&
              HudBridge::viewport(1280, 720)["safeArea"]["right"] == 0,
          "Viewport safe areas");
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
  bridge.applyCommand(stick);
  bridge.queueZeroPulse();
  vcam::IpcPosePacket pose;
  bridge.applyPose(pose, {});
  require(pose.flags == (vcam::kHold | vcam::kKillRoll | vcam::kZeroOutPulse) && pose.axisScale[0] == 2 &&
              pose.posCutoff == 1.25 && pose.joystickLook[1] == -0.5 && pose.joystickMove[2] == -1,
          "Map modifiers and sticks to pose");
  bridge.resetInput();
  pose = {};
  bridge.applyPose(pose, {});
  require(!(pose.flags & vcam::kZeroOutPulse) && pose.joystickMove[2] == 0 && pose.joystickLook[1] == 0,
          "Disconnect neutralizes sticks and recenter edge");
  ipc = bridge.applyCommand(
      {{"type", "transport"}, {"action", "goto_frame"}, {"frame", -25}, {"overrideTake", "Take 01"}});
  require(ipc && (*ipc)["frame"] == -25 && (*ipc)["overrideTake"] == "Take 01", "Transport IPC mapping");

  bridge.applyCommand({{"type", "takeAction"}, {"action", "create"}, {"name", "New Take"}});
  bridge.applyCommand({{"type", "bookmarkAction"}, {"action", "save"}, {"name", "Before"}});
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
  return 0;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
}
