#include "vcam/session_state.hpp"

#include <algorithm>

namespace vcam {

bool SessionState::onPlayerConnected(uint64_t playerId) {
  std::lock_guard lock(mutex_);
  if (!isConnectedLocked(playerId)) {
    connectedPlayers_.push_back(playerId);
  }
  if (!qualityOwner_.has_value()) {
    qualityOwner_ = playerId;
  }
  return *qualityOwner_ == playerId;
}

SessionState::DisconnectEffects SessionState::onPlayerDisconnected(uint64_t playerId) {
  std::lock_guard lock(mutex_);
  DisconnectEffects effects;

  std::erase(connectedPlayers_, playerId);
  eraseFromQueueLocked(playerId);

  if (transformHolder_.has_value() && *transformHolder_ == playerId) {
    transformHolder_.reset();
    while (!transformQueue_.empty()) {
      const uint64_t nextHolder = transformQueue_.front();
      transformQueue_.pop_front();
      if (isConnectedLocked(nextHolder)) {
        transformHolder_ = nextHolder;
        effects.promotedTransformHolder = TransformGrantNotification{nextHolder, true};
        break;
      }
    }
  }

  if (qualityOwner_.has_value() && *qualityOwner_ == playerId) {
    qualityOwner_.reset();
    if (!connectedPlayers_.empty()) {
      qualityOwner_ = connectedPlayers_.front();
      effects.newQualityOwner = qualityOwner_;
    }
  }

  return effects;
}

std::vector<TransformGrantNotification> SessionState::requestTransformControl(uint64_t playerId, bool force) {
  std::lock_guard lock(mutex_);
  std::vector<TransformGrantNotification> notifications;
  if (!isConnectedLocked(playerId)) {
    return notifications;
  }

  if (!transformHolder_.has_value()) {
    transformHolder_ = playerId;
    eraseFromQueueLocked(playerId);
    notifications.push_back({playerId, true});
    return notifications;
  }

  if (*transformHolder_ == playerId) {
    notifications.push_back({playerId, true});
    return notifications;
  }

  if (force) {
    const uint64_t previousHolder = *transformHolder_;
    transformHolder_ = playerId;
    eraseFromQueueLocked(playerId);
    notifications.push_back({previousHolder, false});
    notifications.push_back({playerId, true});
    return notifications;
  }

  if (std::ranges::find(transformQueue_, playerId) == transformQueue_.end()) {
    transformQueue_.push_back(playerId);
  }
  notifications.push_back({playerId, false});
  return notifications;
}

bool SessionState::onImplicitArKitTransform(uint64_t playerId) {
  std::lock_guard lock(mutex_);
  if (!isConnectedLocked(playerId)) {
    return false;
  }
  if (!transformHolder_.has_value()) {
    transformHolder_ = playerId;
    eraseFromQueueLocked(playerId);
  }
  return transformHolder_.has_value() && *transformHolder_ == playerId;
}

void SessionState::recordArKitEvent() noexcept {
  std::lock_guard lock(mutex_);
  ++arkitEventCount_;
}

uint64_t SessionState::takeArKitEventCountAndReset() noexcept {
  std::lock_guard lock(mutex_);
  const uint64_t count = arkitEventCount_;
  arkitEventCount_ = 0;
  return count;
}

bool SessionState::ownsQualityControl(uint64_t playerId) const {
  std::lock_guard lock(mutex_);
  return qualityOwner_.has_value() && *qualityOwner_ == playerId;
}

std::optional<uint64_t> SessionState::qualityOwner() const {
  std::lock_guard lock(mutex_);
  return qualityOwner_;
}

std::optional<uint64_t> SessionState::transformHolder() const {
  std::lock_guard lock(mutex_);
  return transformHolder_;
}

std::vector<uint64_t> SessionState::queuedTransformRequesters() const {
  std::lock_guard lock(mutex_);
  return {transformQueue_.begin(), transformQueue_.end()};
}

void SessionState::eraseFromQueueLocked(uint64_t playerId) {
  std::erase(transformQueue_, playerId);
}

bool SessionState::isConnectedLocked(uint64_t playerId) const {
  return std::ranges::find(connectedPlayers_, playerId) != connectedPlayers_.end();
}

} // namespace vcam
