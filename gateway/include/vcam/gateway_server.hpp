#pragma once

#include "vcam/discovery_beacon.hpp"
#include "vcam/d3d11_hud_compositor.hpp"
#include "vcam/hud_bridge.hpp"
#include "vcam/hud_renderer.hpp"
#include "vcam/ipc_protocol.hpp"
#include "vcam/mf_h264_encoder.hpp"
#include "vcam/pose_math.hpp"
#include "vcam/protocol.hpp"
#include "vcam/session_state.hpp"
#include "vcam/test_pattern_source.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace vcam {

enum class VideoSource { Auto, Mobu, Pattern };

struct GatewayConfig {
  uint16_t wsPort{8080};
  std::string friendlyName{"MobuVCam"};
  std::string streamerId{"MobuVCam"};
  EncoderBackend encoderBackend{EncoderBackend::Auto};
  uint32_t width{1280};
  uint32_t height{720};
  uint32_t fps{60};
  uint32_t bitrateBps{10'000'000};
  uint32_t durationSec{0};
  VideoSource source{VideoSource::Auto};
  uint16_t ipcPosePort{kIpcPosePort};
  uint16_t ipcCtrlPort{kIpcControlPort};
  std::string frameShm{kDefaultFrameShm};
  bool enableHud{true};
  std::string hudDir, hudUrl;
  std::optional<double> hudScaleOverride;
  std::optional<std::string> hudLanguageOverride;
  std::string hudPrefsPath;
  uint32_t iceDisconnectGraceMs{6000};
  uint32_t wsIdleTimeoutMs{30000};
  uint32_t unsubscribedTimeoutMs{15000};
  uint32_t dcSendFailureThreshold{3};
  ControlPolicy controlPolicy{ControlPolicy::Queue};
  QualityPolicy qualityPolicy{QualityPolicy::FollowOperator};
  uint32_t maxClients{8};
};

/// Standalone Unreal VCam / PixelStreaming v1 Gateway server.
class GatewayServer {
public:
  using HudRendererFactory = std::function<std::unique_ptr<IHudRenderer>()>;
  explicit GatewayServer(HudRendererFactory createHudRenderer = createCefHudRenderer);
  ~GatewayServer();

  GatewayServer(const GatewayServer&) = delete;
  GatewayServer& operator=(const GatewayServer&) = delete;

  bool start(const GatewayConfig& config);
  void stop();

  bool isRunning() const noexcept { return running_.load(std::memory_order_acquire); }
  uint16_t boundWsPort() const noexcept;
  uint16_t boundIpcCtrlPort() const { return controlServer_.port(); }

private:
  struct PeerSession;

  void logLine(const std::string& msg);
  void onWebSocketClient(const std::shared_ptr<void>& wsVoid);
  void handleSignallingText(const std::shared_ptr<PeerSession>& session, const std::string& text);
  void startPeerSubscription(const std::shared_ptr<PeerSession>& session);
  void setupPeerCallbacks(const std::shared_ptr<PeerSession>& session);
  void setupDataChannelCallbacks(const std::shared_ptr<PeerSession>& session);
  void handleDataChannelBinary(const std::shared_ptr<PeerSession>& session,
                               std::span<const uint8_t> bytes);
  enum class CleanupReason { Disconnect, Watchdog, StaleSibling };
  void cleanupPeer(uint64_t playerId, CleanupReason reason = CleanupReason::Disconnect);
  void closeRetiredPeers();
  void startHud();
  void stopHud();
  void handleHudMessage(const std::string& raw);
  void flushHudPatchLocked();
  void sendJoystickPoseLocked();
  void resetInputLocked();
  void releaseHudInput(uint64_t playerId);
  void sendHudPrompt(const nlohmann::json& command);
  std::shared_ptr<PeerSession> findPeer(uint64_t playerId);
  void applyQualityNotifications(const std::vector<QualityControlNotification>& notifications);
  void broadcastSessionSummary(bool force = false);

  void sendWsBinaryJson(const std::shared_ptr<PeerSession>& session, const nlohmann::json& j);
  bool sendDcBinary(const std::shared_ptr<PeerSession>& session,
                    const std::vector<uint8_t>& bytes);
  void requestKeyFrame() noexcept;
  void refreshPeerStream();
  void requestResolutionChange(uint32_t width, uint32_t height);

  void videoPumpLoop();
  void oneHzTimerLoop();

  struct WebRtcHolder;

  GatewayConfig config_{};
  Guid instanceGuid_{};
  std::atomic<bool> running_{false};
  std::atomic<bool> streamReady_{false};
  std::atomic<bool> forceKeyFrame_{true};
  std::atomic<uint64_t> nextPlayerId_{1};

  std::mutex resizeMutex_;
  std::optional<ResolutionCommand> pendingResize_;

  std::mutex logMutex_;
  std::mutex sessionsMutex_;
  std::unordered_map<uint64_t, std::shared_ptr<PeerSession>> sessions_;
  std::vector<std::shared_ptr<PeerSession>> retiredPeers_;

  // Serialize ownership changes with their outbound messages and privileged input.
  std::mutex arbitrationMutex_;
  SessionState sessionState_;
  std::optional<SessionSummary> lastSessionSummary_;
  UdpPoseSender poseSender_;
  TcpJsonServer controlServer_;
  std::atomic<uint64_t> poseSeq_{0};
  std::optional<ipc::SetResolution> lastResolution_;
  DiscoveryBeacon discoveryBeacon_;
  TestPatternSource patternSource_;
  MfH264Encoder encoder_;
  std::mutex hudMutex_;
  HudBridge hudBridge_;
  std::filesystem::path hudPrefsPath_;
  std::unique_ptr<IHudRenderer> hudRenderer_;
  HudRendererFactory createHudRenderer_;
  D3D11HudCompositor compositor_;
  uint32_t hudWidth_{}, hudHeight_{};
  std::optional<uint64_t> touchOwner_;
  std::unordered_map<int16_t, uint64_t> promptOwners_;
  std::chrono::steady_clock::time_point lastHudPose_{};
  uint32_t hudPoseCount_{};
  std::unique_ptr<WebRtcHolder> webrtc_;

  // Telemetry state
  std::mutex telemetryMutex_;
  double lastArKitLogSec_{0.0};
  uint64_t arkitFramesSinceLog_{0};

  std::thread videoThread_;
  std::thread timerThread_;
};

} // namespace vcam
