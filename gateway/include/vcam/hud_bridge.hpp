#pragma once

#include "vcam/ipc_protocol.hpp"
#include "vcam/pose_math.hpp"
#include <chrono>
#include <map>

namespace vcam {

// Accessed under GatewayServer's HUD lock so snapshots, edits and posted patches stay ordered.
class HudBridge {
public:
  using Json = nlohmann::json;
  HudBridge();
  static bool validCommand(const Json& command);
  static Json viewport(uint32_t width, uint32_t height);
  Json snapshot() const;
  Json takePatch();
  std::optional<Json> applyCommand(const Json& command);
  void receiveMobuState(const ipc::MobuState& state, bool hasCameraPose = true);
  void setConnected(bool connected);
  void applyPose(IpcPosePacket& packet, const MobuCameraPose& pose);
  bool hasActiveJoystick() const noexcept;
  void applyJoystickOnlyPose(IpcPosePacket& packet);
  void resetInput();
  void updateRates(double streamFps, double poseHz, bool hasControl, bool tracking);
  void queueZeroPulse() { ++pendingZero_; }

private:
  void applyControls(IpcPosePacket& packet);
  void patch(const Json& changes);
  void bookmarkAction(const Json& command);
  void takeAction(const Json& command);
  Json state_, dirty_ = Json::object();
  std::map<std::string, Json> bookmarkValues_;
  std::vector<ipc::BookmarkInfo> reportedBookmarks_;
  bool hasEvaluatedPose_{};
  uint64_t bookmarkSequence_{};
  uint64_t pendingZero_{};
  std::array<float, 3> move_{};
  std::array<float, 2> look_{};
  static constexpr std::array<float, 16> identityMatrix_{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  std::array<float, 16> lastUeMatrix_{identityMatrix_}, lastOpticalMatrix_{identityMatrix_};
};

} // namespace vcam
