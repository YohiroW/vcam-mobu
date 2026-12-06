#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <nlohmann/json.hpp>

namespace vcam {

inline constexpr uint16_t kIpcPosePort = 19850;
inline constexpr uint16_t kIpcControlPort = 19851;
inline constexpr uint32_t kPoseMagic = 0x504D4356u;
enum PoseFlags : uint16_t {
  kHasControl = 1, kHold = 2, kKillRoll = 4, kZeroOutPulse = 8
};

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
struct SetResolution {
  static constexpr auto type = "setResolution";
  uint32_t width{}, height{};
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
};
struct FrameReady {
  static constexpr auto type = "frameReady";
  std::string shmName;
  uint32_t generation{};
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(SetResolution, width, height)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(SetCameraParams, focalLengthMm, filmWidthMm, filmHeightMm, focusDistance, aperture)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(SetModifiers, axisScale, posCutoff, rotCutoff, killRoll, hold, zeroOut)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Transport, action, frame, overrideTake)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(MobuState, connected, cameraName, focalLengthMm, filmWidthMm, filmHeightMm,
                                   fovDeg, isPlaying, isRecording, currentFrame, startFrame, stopFrame,
                                   fps, takeName, timecode, captureMode, captureTransport, captureWidth, captureHeight)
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

} // namespace vcam
