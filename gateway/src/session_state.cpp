#include "vcam/session_state.hpp"

#include <algorithm>

namespace vcam {

std::string_view toString(ControlPolicy policy) {
  switch (policy) {
    case ControlPolicy::Queue:
      return "queue";
    case ControlPolicy::Lock:
      return "lock";
    case ControlPolicy::FirstOnly:
      return "first-only";
  }
  return {};
}

std::optional<ControlPolicy> parseControlPolicy(std::string_view value) {
  for (auto policy : {ControlPolicy::Queue, ControlPolicy::Lock, ControlPolicy::FirstOnly}) {
    if (value == toString(policy)) {
      return policy;
    }
  }
  return std::nullopt;
}

std::string_view toString(QualityPolicy policy) {
  switch (policy) {
    case QualityPolicy::FollowOperator:
      return "operator";
    case QualityPolicy::FirstConnected:
      return "first";
  }
  return {};
}

std::optional<QualityPolicy> parseQualityPolicy(std::string_view value) {
  for (auto policy : {QualityPolicy::FollowOperator, QualityPolicy::FirstConnected}) {
    if (value == toString(policy)) {
      return policy;
    }
  }
  return std::nullopt;
}

SessionState::SessionState(SessionPolicyConfig policy) : policy_(policy) {}

void SessionState::setPolicy(const SessionPolicyConfig& policy) {
  std::lock_guard lock(mutex_);
  policy_ = policy;
  if (policy_.controlPolicy == ControlPolicy::FirstOnly) {
    transformQueue_.clear();
  }
  updateQualityOwnerLocked();
}

SessionPolicyConfig SessionState::policy() const {
  std::lock_guard lock(mutex_);
  return policy_;
}

SessionSummary SessionState::summary() const {
  std::lock_guard lock(mutex_);
  const auto count = static_cast<uint32_t>(connectedPlayers_.size());
  return {count, count - (transformHolder_ ? 1u : 0u), static_cast<uint32_t>(transformQueue_.size()),
          transformHolder_, qualityOwner_, policy_.controlPolicy, policy_.qualityPolicy};
}

std::vector<QualityControlNotification> SessionState::updateQualityOwnerLocked() {
  std::optional<uint64_t> next;
  if (policy_.qualityPolicy == QualityPolicy::FollowOperator && transformHolder_) {
    next = transformHolder_;
  } else if (!connectedPlayers_.empty()) {
    next = connectedPlayers_.front();
  }
  std::vector<QualityControlNotification> updates;
  if (qualityOwner_ != next) {
    if (qualityOwner_) {
      updates.push_back({*qualityOwner_, false});
    }
    qualityOwner_ = next;
    if (next) {
      updates.push_back({*next, true});
    }
  }
  return updates;
}

bool SessionState::tryConnectPlayer(uint64_t playerId, bool& ownsQualityOut) {
  std::lock_guard lock(mutex_);
  if (!isConnectedLocked(playerId)) {
    if (policy_.maxClients > 0 && connectedPlayers_.size() >= policy_.maxClients) {
      ownsQualityOut = false;
      return false;
    }
    connectedPlayers_.push_back(playerId);
    updateQualityOwnerLocked();
  }
  ownsQualityOut = qualityOwner_ == playerId;
  return true;
}

bool SessionState::onPlayerConnected(uint64_t playerId) {
  bool ownsQuality{};
  return tryConnectPlayer(playerId, ownsQuality) && ownsQuality;
}

SessionState::DisconnectEffects SessionState::onPlayerDisconnected(uint64_t playerId) {
  std::lock_guard lock(mutex_);
  DisconnectEffects effects;

  std::erase(connectedPlayers_, playerId);
  eraseFromQueueLocked(playerId);

  if (transformHolder_.has_value() && *transformHolder_ == playerId) {
    transformHolder_.reset();
    if (!transformQueue_.empty()) {
      const uint64_t nextHolder = transformQueue_.front();
      transformQueue_.pop_front();
      transformHolder_ = nextHolder;
      effects.promotedTransformHolder = TransformGrantNotification{nextHolder, true};
    }
  }

  effects.qualityUpdates = updateQualityOwnerLocked();
  if (!effects.qualityUpdates.empty()) {
    effects.newQualityOwner = qualityOwner_;
  }

  return effects;
}

std::vector<TransformGrantNotification> SessionState::requestTransformControl(uint64_t playerId, bool force) {
  return requestTransformControlWithPolicy(playerId, force).transformNotifications;
}

TransformRequestResult SessionState::requestTransformControlWithPolicy(uint64_t playerId, bool force) {
  std::lock_guard lock(mutex_);
  TransformRequestResult result;
  if (!isConnectedLocked(playerId)) {
    return result;
  }

  if (transformHolder_ && transformHolder_ != playerId) {
    if (!force || policy_.controlPolicy != ControlPolicy::Queue) {
      if (policy_.controlPolicy != ControlPolicy::FirstOnly &&
          std::ranges::find(transformQueue_, playerId) == transformQueue_.end()) {
        transformQueue_.push_back(playerId);
      }
      result.transformNotifications.push_back({playerId, false});
      return result;
    }
    result.transformNotifications.push_back({*transformHolder_, false});
  }

  transformHolder_ = playerId;
  eraseFromQueueLocked(playerId);
  result.transformNotifications.push_back({playerId, true});
  result.qualityNotifications = updateQualityOwnerLocked();
  return result;
}

bool SessionState::onImplicitArKitTransform(uint64_t playerId) {
  return onImplicitArKitTransformWithPolicy(playerId).hasControl;
}

ImplicitArKitResult SessionState::onImplicitArKitTransformWithPolicy(uint64_t playerId) {
  std::lock_guard lock(mutex_);
  if (!isConnectedLocked(playerId)) {
    return {};
  }
  if (!transformHolder_.has_value()) {
    transformHolder_ = playerId;
    eraseFromQueueLocked(playerId);
    return {true, updateQualityOwnerLocked(), true};
  }
  return {transformHolder_ == playerId, {}, false};
}

bool SessionState::canControlTouch(uint64_t playerId) const {
  std::lock_guard lock(mutex_);
  if (transformHolder_) {
    return transformHolder_ == playerId;
  }
  return !connectedPlayers_.empty() && connectedPlayers_.front() == playerId;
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
