#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string_view>
#include <vector>

namespace vcam {

enum class ControlPolicy { Queue, Lock, FirstOnly };
enum class QualityPolicy { FollowOperator, FirstConnected };

std::optional<ControlPolicy> parseControlPolicy(std::string_view value);
std::string_view toString(ControlPolicy policy);
std::optional<QualityPolicy> parseQualityPolicy(std::string_view value);
std::string_view toString(QualityPolicy policy);

struct SessionPolicyConfig {
  ControlPolicy controlPolicy{ControlPolicy::Queue};
  QualityPolicy qualityPolicy{QualityPolicy::FirstConnected};
  uint32_t maxClients{8};
};

struct TransformGrantNotification {
  uint64_t playerId{};
  bool hasControl{};
  bool operator==(const TransformGrantNotification&) const = default;
};

struct QualityControlNotification {
  uint64_t playerId{};
  bool hasQuality{};
  bool operator==(const QualityControlNotification&) const = default;
};

struct TransformRequestResult {
  std::vector<TransformGrantNotification> transformNotifications;
  std::vector<QualityControlNotification> qualityNotifications;
};

struct ImplicitArKitResult {
  bool hasControl{};
  std::vector<QualityControlNotification> qualityNotifications;
  bool claimed{};
};

struct SessionSummary {
  uint32_t connectedClients{};
  uint32_t viewerCount{};
  uint32_t queuedCount{};
  std::optional<uint64_t> operatorId;
  std::optional<uint64_t> qualityOwnerId;
  ControlPolicy controlPolicy{};
  QualityPolicy qualityPolicy{};
  bool operator==(const SessionSummary&) const = default;
};

/// Thread-safe session state implementing Unreal VCam's quality, transform ownership,
/// wait-queue promotion, and 1Hz ARKit event accounting policies.
class SessionState {
public:
  explicit SessionState(SessionPolicyConfig policy = {});
  void setPolicy(const SessionPolicyConfig& policy);
  SessionPolicyConfig policy() const;
  SessionSummary summary() const;

  /// Admission and capacity reservation happen under the same lock.
  bool tryConnectPlayer(uint64_t playerId, bool& ownsQualityOut);
  /// Registers a newly connected player. Returns true if this player owns QualityControl.
  bool onPlayerConnected(uint64_t playerId);

  /// Removes a disconnected player, returning any transform grant promoted from the wait queue
  /// and optionally the new quality owner if quality control shifted.
  struct DisconnectEffects {
    std::optional<TransformGrantNotification> promotedTransformHolder;
    std::optional<uint64_t> newQualityOwner;
    std::vector<QualityControlNotification> qualityUpdates;
  };
  DisconnectEffects onPlayerDisconnected(uint64_t playerId);

  /// Handles VCamRequestTransformControl. Returns targeted VCamGrantTransformControl messages.
  std::vector<TransformGrantNotification> requestTransformControl(uint64_t playerId, bool force);
  TransformRequestResult requestTransformControlWithPolicy(uint64_t playerId, bool force);

  /// Legacy client fallback: if no player currently holds transform control, implicitly grant it.
  /// Returns true if playerId holds transform control after this check.
  bool onImplicitArKitTransform(uint64_t playerId);
  ImplicitArKitResult onImplicitArKitTransformWithPolicy(uint64_t playerId);
  bool canControlTouch(uint64_t playerId) const;

  /// Increments the 1Hz ARKit received-event counter (called before ownership filtering).
  void recordArKitEvent() noexcept;

  /// Atomically reads and resets the 1Hz ARKit received-event counter.
  uint64_t takeArKitEventCountAndReset() noexcept;

  /// Handles RequestQualityControl; preserves existing quality owner to prevent two-phone loops.
  bool ownsQualityControl(uint64_t playerId) const;
  std::optional<uint64_t> qualityOwner() const;
  std::optional<uint64_t> transformHolder() const;
  std::vector<uint64_t> queuedTransformRequesters() const;

private:
  std::vector<QualityControlNotification> updateQualityOwnerLocked();
  void eraseFromQueueLocked(uint64_t playerId);
  bool isConnectedLocked(uint64_t playerId) const;

  mutable std::mutex mutex_;
  SessionPolicyConfig policy_;
  std::vector<uint64_t> connectedPlayers_;
  std::optional<uint64_t> qualityOwner_;
  std::optional<uint64_t> transformHolder_;
  std::deque<uint64_t> transformQueue_;
  uint64_t arkitEventCount_{0};
};

} // namespace vcam
