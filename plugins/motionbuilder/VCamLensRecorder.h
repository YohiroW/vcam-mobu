#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace vcam {

enum class LensChannel : uint8_t {
  FocalLength = 0,
  FocusDistance = 1,
  Aperture = 2,
};

struct LensValues {
  double focalLengthMm{};
  double focusDistance{};
  double aperture{};
};

struct LensAnimatedFlags {
  bool focal{};
  bool focus{};
  bool aperture{};
};

struct LensKeyWrite {
  LensChannel channel{};
  int64_t timeTick{};
  double value{};
  bool clearBefore{};
  int64_t clearAfterTick{};
};

/// Tracks per-channel baseline, mid-take activation backfill, and forward overdub range cleanup.
class LensRecorder {
public:
  bool active() const noexcept { return active_; }

  bool isChannelRecording(LensChannel ch) const noexcept {
    return channels_[static_cast<size_t>(ch)].recording;
  }

  double channelValue(LensChannel ch) const noexcept {
    return channels_[static_cast<size_t>(ch)].value;
  }

  void reset() noexcept {
    active_ = false;
    hasTick_ = false;
    hasPrevTick_ = false;
    startTick_ = 0;
    prevTick_ = 0;
    lastTick_ = 0;
    channels_ = {};
  }

  void end() noexcept { reset(); }

  void begin(int64_t startTick, const LensValues& current, const LensAnimatedFlags& alreadyAnimated) noexcept {
    reset();
    active_ = true;
    hasTick_ = true;
    startTick_ = startTick;
    lastTick_ = startTick;
    for (size_t i = 0; i < channels_.size(); ++i) {
      auto& ch = channels_[i];
      ch.value = channelValue(current, i);
      ch.hasValue = std::isfinite(ch.value) && ch.value > 0.0;
      ch.recording = channelAnimated(alreadyAnimated, i) && ch.hasValue;
    }
  }

  void refreshIdleBaseline(int64_t tick, const LensValues& current,
                           const LensAnimatedFlags& alreadyAnimated) noexcept {
    if (!active_ || (hasTick_ && tick != startTick_)) {
      return;
    }
    for (size_t i = 0; i < channels_.size(); ++i) {
      auto& ch = channels_[i];
      if (ch.recording) {
        continue;
      }
      ch.value = channelValue(current, i);
      ch.hasValue = std::isfinite(ch.value) && ch.value > 0.0;
      ch.recording = channelAnimated(alreadyAnimated, i) && ch.hasValue;
    }
  }

  void recordTick(int64_t tick, std::vector<LensKeyWrite>& out) {
    if (!active_) {
      return;
    }
    if (!hasTick_) {
      startTick_ = lastTick_ = tick;
      hasTick_ = true;
      hasPrevTick_ = false;
    } else if (tick < startTick_) {
      startTick_ = lastTick_ = tick;
      hasPrevTick_ = false;
    } else if (tick > lastTick_) {
      prevTick_ = lastTick_;
      hasPrevTick_ = true;
      lastTick_ = tick;
    } else if (tick < lastTick_) {
      lastTick_ = tick;
      hasPrevTick_ = false;
    }
    for (size_t i = 0; i < channels_.size(); ++i) {
      auto& ch = channels_[i];
      if (!ch.recording || !ch.hasValue) {
        continue;
      }
      if (ch.hasLastKey && tick == ch.lastKeyTick && std::abs(ch.value - ch.lastKeyValue) <= 1e-9) {
        continue;
      }
      const bool clearBefore = ch.hasLastKey && tick > ch.lastKeyTick;
      out.push_back({static_cast<LensChannel>(i), tick, ch.value, clearBefore, ch.lastKeyTick});
      ch.hasLastKey = true;
      ch.lastKeyTick = tick;
      ch.lastKeyValue = ch.value;
    }
  }

  void applyParams(int64_t tick, const LensValues& incoming, std::vector<LensKeyWrite>& out) {
    if (!active_) {
      return;
    }
    for (size_t i = 0; i < channels_.size(); ++i) {
      const double next = channelValue(incoming, i);
      if (!std::isfinite(next) || next <= 0.0) {
        continue;
      }
      auto& ch = channels_[i];
      const auto chEnum = static_cast<LensChannel>(i);
      const bool changed = !ch.hasValue || std::abs(next - ch.value) > 1e-6;
      if (!ch.recording) {
        if (!changed) {
          continue;
        }
        const double prior = ch.value;
        const bool hadPrior = ch.hasValue;
        ch.recording = true;
        if (hasTick_ && hadPrior && startTick_ < tick) {
          out.push_back({chEnum, startTick_, prior, false, 0});
          ch.hasLastKey = true;
          ch.lastKeyTick = startTick_;
          ch.lastKeyValue = prior;
          const int64_t holdTick =
              (lastTick_ < tick) ? lastTick_ : (hasPrevTick_ && prevTick_ < tick ? prevTick_ : startTick_);
          if (holdTick > startTick_ && holdTick < tick) {
            out.push_back({chEnum, holdTick, prior, true, startTick_});
            ch.lastKeyTick = holdTick;
            ch.lastKeyValue = prior;
          }
        }
      }
      ch.value = next;
      ch.hasValue = true;
      if (!(ch.hasLastKey && tick == ch.lastKeyTick && std::abs(next - ch.lastKeyValue) <= 1e-9)) {
        const bool clearBefore = ch.hasLastKey && tick > ch.lastKeyTick;
        out.push_back({chEnum, tick, next, clearBefore, ch.lastKeyTick});
        ch.hasLastKey = true;
        ch.lastKeyTick = tick;
        ch.lastKeyValue = next;
      }
    }
    if (!hasTick_) {
      startTick_ = lastTick_ = tick;
      hasTick_ = true;
      hasPrevTick_ = false;
    } else if (tick > lastTick_) {
      prevTick_ = lastTick_;
      hasPrevTick_ = true;
      lastTick_ = tick;
    }
  }

private:
  struct ChannelState {
    double value{};
    bool hasValue{};
    bool recording{};
    bool hasLastKey{};
    int64_t lastKeyTick{};
    double lastKeyValue{};
  };

  static double channelValue(const LensValues& values, size_t index) noexcept {
    switch (index) {
      case 0:
        return values.focalLengthMm;
      case 1:
        return values.focusDistance;
      default:
        return values.aperture;
    }
  }

  static bool channelAnimated(const LensAnimatedFlags& flags, size_t index) noexcept {
    switch (index) {
      case 0:
        return flags.focal;
      case 1:
        return flags.focus;
      default:
        return flags.aperture;
    }
  }

  bool active_{};
  bool hasTick_{};
  bool hasPrevTick_{};
  int64_t startTick_{};
  int64_t prevTick_{};
  int64_t lastTick_{};
  std::array<ChannelState, 3> channels_{};
};

} // namespace vcam
