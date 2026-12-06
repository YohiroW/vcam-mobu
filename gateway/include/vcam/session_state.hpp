#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <vector>

namespace vcam {

struct TransformGrantNotification {
  uint64_t playerId{};
  bool hasControl{};
};

/// Thread-safe session state implementing Unreal VCam's quality, transform ownership,
/// wait-queue promotion, and 1Hz ARKit event accounting policies.
class SessionState {
public:
  /// Registers a newly connected player. Returns true if this player owns QualityControl.
  bool onPlayerConnected(uint64_t playerId);

  /// Removes a disconnected player, returning any transform grant promoted from the wait queue
  /// and optionally the new quality owner if quality control shifted.
  struct DisconnectEffects {
    std::optional<TransformGrantNotification> promotedTransformHolder;
    std::optional<uint64_t> newQualityOwner;
  };
  DisconnectEffects onPlayerDisconnected(uint64_t playerId);

  /// Handles VCamRequestTransformControl. Returns targeted VCamGrantTransformControl messages.
  std::vector<TransformGrantNotification> requestTransformControl(uint64_t playerId, bool force);

  /// Legacy client fallback: if no player currently holds transform control, implicitly grant it.
  /// Returns true if playerId holds transform control after this check.
  bool onImplicitArKitTransform(uint64_t playerId);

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
  void eraseFromQueueLocked(uint64_t playerId);
  bool isConnectedLocked(uint64_t playerId) const;

  mutable std::mutex mutex_;
  std::vector<uint64_t> connectedPlayers_;
  std::optional<uint64_t> qualityOwner_;
  std::optional<uint64_t> transformHolder_;
  std::deque<uint64_t> transformQueue_;
  uint64_t arkitEventCount_{0};
};

} // namespace vcam
