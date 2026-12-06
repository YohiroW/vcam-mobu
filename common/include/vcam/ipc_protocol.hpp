#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace vcam {

inline constexpr uint16_t kIpcPosePort = 19850;
inline constexpr uint16_t kIpcControlPort = 19851;
inline constexpr uint32_t kPoseMagic = 0x504D4356u;
enum PoseFlags : uint16_t {
  kHasControl = 1, kHold = 2, kKillRoll = 4, kZeroOutPulse = 8, kLocalFlight = 16
};
// A control-only sample has no new phone timestamp. Its matrices repeat the last pose for v1 readers.
inline constexpr double kJoystickOnlyTimestamp = -1.0;

// Naturally aligned, padding-free v1 wire layout on little-endian Windows x64.
struct IpcPosePacket {
  uint32_t magic{kPoseMagic};
  uint16_t version{1}, flags{};
  uint64_t seq{};
  double timestampSec{};
  std::array<float, 16> ueMatrixRowMajor{}, mobuOpticalColMajor{};
  std::array<float, 3> axisScale{1, 1, 1};
  float posCutoff{}, rotCutoff{};
  std::array<float, 3> joystickMove{};
  std::array<float, 2> joystickLook{};
};

using PoseBytes = std::array<uint8_t, 192>;
PoseBytes serializePosePacket(const IpcPosePacket& packet) noexcept;
std::optional<IpcPosePacket> deserializePosePacket(std::span<const uint8_t> bytes) noexcept;

struct UdpSocketState;
class UdpPoseSender {
public:
  UdpPoseSender();
  ~UdpPoseSender();
  bool open(uint16_t port = kIpcPosePort);
  void close();
  bool send(const IpcPosePacket& packet);
private:
  std::unique_ptr<UdpSocketState> state_;
};

class UdpPoseReceiver {
public:
  UdpPoseReceiver();
  ~UdpPoseReceiver();
  bool open(uint16_t port = kIpcPosePort);
  void close();
  uint16_t port() const;
  std::optional<IpcPosePacket> tryReceive(); // nonblocking
private:
  std::unique_ptr<UdpSocketState> state_;
};

// IPC v1 JSON bodies. makeIpcJson adds the type discriminator. Use json.get<T>()
// after dispatching on type. overrideTake is a take name (empty keeps the current take).
namespace ipc {
struct Heartbeat {
  static constexpr auto type = "heartbeat";
  uint64_t seq{};
};
struct SetResolution {
  static constexpr auto type = "setResolution";
  uint32_t width{}, height{};
};
struct GatewayStatus {
  static constexpr auto type = "gatewayStatus";
  uint32_t connectedClients{}, viewerCount{}, queuedCount{};
  bool hasOperator{};
  std::string controlPolicy{"queue"};
};
struct SetCameraParams {
  static constexpr auto type = "setCameraParams";
  double focalLengthMm{}, filmWidthMm{}, filmHeightMm{}, focusDistance{}, aperture{};
};
struct SetModifiers {
  static constexpr auto type = "setModifiers";
  std::array<float, 3> axisScale{1, 1, 1};
  float posCutoff{}, rotCutoff{};
  bool killRoll{}, hold{}, zeroOut{};
};
struct Transport {
  static constexpr auto type = "transport";
  std::string action;
  int64_t frame{};
  std::string overrideTake;
};
struct RequestState {
  static constexpr auto type = "requestState";
};
struct TakeInfo {
  std::string name;
  int64_t startFrame{}, stopFrame{};
  bool operator==(const TakeInfo&) const = default;
};
struct BookmarkInfo {
  std::string id;
  uint64_t index{};
  std::string name;
  double focalLengthMm{35.0}, filmWidthMm{24.0}, filmHeightMm{13.5};
  double focusDistance{250.0}, aperture{2.8};
  std::array<double, 3> positionCm{};
  std::array<double, 4> orientationQuat{0, 0, 0, 1};
  std::array<double, 3> eulerDeg{}; // Optical pan, tilt, roll.
  bool operator==(const BookmarkInfo&) const = default;
};
struct SetJoystickConfig {
  static constexpr auto type = "setJoystickConfig";
  bool localFlight{};
  float moveSpeed{1.0f}, lookSpeed{1.0f};
};
struct TakeAction {
  static constexpr auto type = "takeAction";
  std::string action, name;
};
struct BookmarkAction {
  static constexpr auto type = "bookmarkAction";
  std::string action, id, name;
  int delta{};
};
struct MobuState {
  static constexpr auto type = "mobuState";
  bool connected{};
  std::string cameraName;
  double focalLengthMm{}, filmWidthMm{}, filmHeightMm{}, fovDeg{};
  bool isPlaying{}, isRecording{};
  int64_t currentFrame{}, startFrame{}, stopFrame{};
  double fps{};
  std::string takeName, timecode, captureMode, captureTransport;
  uint32_t captureWidth{}, captureHeight{};
  double focusDistance{250.0}, aperture{2.8};
  bool isLooping{};
  std::array<double, 3> positionCm{};
  double panDeg{}, tiltDeg{}, rollDeg{};
  std::array<float, 3> axisScale{1, 1, 1};
  float posCutoff{}, rotCutoff{};
  bool killRoll{}, hold{}, localFlight{};
  float moveSpeed{1.0f}, lookSpeed{1.0f};
  std::vector<TakeInfo> takes;
  std::vector<BookmarkInfo> bookmarks;
  std::string activeBookmarkId;
  bool operator==(const MobuState&) const = default;
};
struct FrameReady {
  static constexpr auto type = "frameReady";
  std::string shmName;
  uint32_t generation{};
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Heartbeat, seq)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(SetResolution, width, height)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(GatewayStatus, connectedClients, viewerCount, queuedCount,
                                                hasOperator, controlPolicy)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(SetCameraParams, focalLengthMm, filmWidthMm, filmHeightMm, focusDistance, aperture)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(SetModifiers, axisScale, posCutoff, rotCutoff, killRoll, hold, zeroOut)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Transport, action, frame, overrideTake)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(TakeInfo, name, startFrame, stopFrame)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(BookmarkInfo, id, index, name, focalLengthMm, filmWidthMm,
    filmHeightMm, focusDistance, aperture, positionCm, orientationQuat, eulerDeg)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(SetJoystickConfig, localFlight, moveSpeed, lookSpeed)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(TakeAction, action, name)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(BookmarkAction, action, id, name, delta)
void to_json(nlohmann::json& j, const MobuState& state);
void from_json(const nlohmann::json& j, MobuState& state);
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(FrameReady, shmName, generation)
inline void to_json(nlohmann::json& j, const RequestState&) { j = nlohmann::json::object(); }
} // namespace ipc

template<class T> nlohmann::json makeIpcJson(const T& message) {
  nlohmann::json json = message;
  json["type"] = T::type;
  return json;
}

struct JsonCallbacks {
  std::function<void(const nlohmann::json&)> onMessage;
  std::function<void(bool)> onConnectionChanged;
};

// Callbacks run on the I/O thread and may call sendJson. Serialize start/stop
// on the owning thread. stop() joins all callbacks before returning.
class TcpJsonChannel {
public:
  void stop();
  bool sendJson(const nlohmann::json& message);
  uint16_t port() const;
protected:
  TcpJsonChannel();
  ~TcpJsonChannel();
  bool startChannel(bool server, uint16_t port, JsonCallbacks callbacks);
private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
class TcpJsonServer final : public TcpJsonChannel {
public:
  bool start(uint16_t port = kIpcControlPort, JsonCallbacks callbacks = {});
};
class TcpJsonClient final : public TcpJsonChannel {
public:
  bool start(uint16_t port = kIpcControlPort, JsonCallbacks callbacks = {});
};

// Poll from the DCC UI thread. Sample the SDK at most once per interval, while
// allowing artist edits and explicit requests to publish immediately.
class MobuStatePublisher {
public:
  using Clock = std::chrono::steady_clock;
  void reset() noexcept;
  template<class ReadState>
  bool poll(TcpJsonChannel& channel, Clock::time_point now, bool dirty, ReadState readState) {
    if (!dirty && now < nextSample_) {
      return false;
    }
    nextSample_ = now + std::chrono::milliseconds(50);
    auto state = readState();
    if (dirty || state.isPlaying || state.isRecording || state != lastReport_ ||
        now - lastSend_ >= std::chrono::seconds(1)) {
      if (channel.sendJson(makeIpcJson(state))) {
        lastReport_ = std::move(state);
        lastSend_ = now;
        return true;
      }
    }
    return false;
  }
private:
  Clock::time_point nextSample_{}, lastSend_{};
  std::optional<ipc::MobuState> lastReport_;
};

} // namespace vcam
