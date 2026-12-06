#include "ORDeviceVCam.h"
#include "vcam/curve_cleanup.hpp"
#include <fbsdk/fbundomanager.h>

#include <algorithm>
#include <format>
#include <utility>

namespace {
using Tick = kLongLong;
using vcam::Keyframe3D;

struct CurveKey {
  Tick tick{};
  float value{};
  FBInterpolation interpolation{kFBInterpolationLinear};
  FBTangentMode mode{kFBTangentModeAuto};
  FBTangentConstantMode constant{};
  FBTangentClampMode clamp{};
  FBTangentWeightMode weights{};
  FBTangentCustomIndex custom{};
  bool broken{}, selected{}, marked{};
  float leftSlope{}, rightSlope{}, leftWeight{}, rightWeight{};
  float tension{}, continuity{}, bias{};
};
using AxisKeys = std::vector<CurveKey>;

CurveKey readKey(FBFCurve& curve, int i) {
  return {curve.KeyGetTime(i).Get(), curve.KeyGetValue(i), curve.KeyGetInterpolation(i),
          curve.KeyGetTangentMode(i), curve.KeyGetTangentConstantMode(i), curve.KeyGetTangentClampMode(i),
          curve.KeyGetTangentWeightMode(i), curve.KeyGetTangentCustomIndex(i), curve.KeyGetTangentBreak(i),
          curve.KeyGetSelected(i), curve.KeyGetMarkedForManipulation(i),
          curve.KeyGetLeftDerivative(i), curve.KeyGetRightDerivative(i),
          curve.KeyGetLeftTangentWeight(i), curve.KeyGetRightTangentWeight(i),
          curve.KeyGetTCBTension(i), curve.KeyGetTCBContinuity(i), curve.KeyGetTCBBias(i)};
}

int lowerBound(FBFCurve& curve, Tick tick) {
  int first = 0, last = curve.Keys.GetCount();
  while (first < last) {
    const int mid = first + (last - first) / 2;
    if (curve.KeyGetTime(mid).Get() < tick) {
      first = mid + 1;
    } else {
      last = mid;
    }
  }
  return first;
}

AxisKeys readAxis(FBFCurve& curve, const VCamRecordRange& range) {
  AxisKeys keys;
  const int count = curve.Keys.GetCount();
  for (int i = lowerBound(curve, range.start.Get()); i < count; ++i) {
    if (curve.KeyGetTime(i).Get() > range.stop.Get()) {
      break;
    }
    keys.push_back(readKey(curve, i));
  }
  return keys;
}

// The SDK stores a key's left handle on the preceding key. A changed neighbor
// can therefore reset an artist's handle even if the artist's key was retained.
void restoreHandles(FBFCurve& curve, int i, const CurveKey& key) {
  if (key.interpolation != kFBInterpolationCubic) {
    return;
  }
  if (curve.KeyGetTangentClampMode(i) != key.clamp) {
    curve.KeySetTangentClampMode(i, key.clamp);
  }
  if (curve.KeyGetTangentBreak(i) != key.broken) {
    curve.KeySetTangentBreak(i, key.broken);
  }
  if (key.mode == kFBTangentModeTCB) {
    curve.KeySetTCBTension(i, key.tension);
    curve.KeySetTCBContinuity(i, key.continuity);
    curve.KeySetTCBBias(i, key.bias);
  } else if (key.mode == kFBTangentModeBreak || key.mode == kFBTangentModeUser) {
    if (curve.KeyGetLeftDerivative(i) != key.leftSlope) {
      curve.KeySetLeftDerivative(i, key.leftSlope);
    }
    if (curve.KeyGetRightDerivative(i) != key.rightSlope) {
      curve.KeySetRightDerivative(i, key.rightSlope);
    }
  }
  if (curve.KeyGetLeftTangentWeight(i) != key.leftWeight) {
    curve.KeySetLeftTangentWeight(i, key.leftWeight);
  }
  if (curve.KeyGetRightTangentWeight(i) != key.rightWeight) {
    curve.KeySetRightTangentWeight(i, key.rightWeight);
  }
  if (curve.KeyGetTangentWeightMode(i) != key.weights) {
    curve.KeySetTangentWeightMode(i, key.weights);
  }
}

bool writeAxis(FBFCurve& curve, Tick start, Tick stop, const AxisKeys& keys) {
  const int first = lowerBound(curve, start);
  int end = first;
  while (end < curve.Keys.GetCount() && curve.KeyGetTime(end).Get() <= stop) {
    ++end;
  }
  std::vector<CurveKey> neighbors;
  if (first > 0) {
    neighbors.push_back(readKey(curve, first - 1));
  }
  if (end < curve.Keys.GetCount()) {
    neighbors.push_back(readKey(curve, end));
  }

  curve.EditBegin();
  struct EndEdit {
    FBFCurve& curve;
    ~EndEdit() { curve.EditEnd(); }
  } edit{curve};
  // Keep keys that survive cleanup in place, including their outgoing tangents.
  auto retained = keys.rbegin();
  for (int i = end - 1; i >= first; --i) {
    const Tick tick = curve.KeyGetTime(i).Get();
    while (retained != keys.rend() && retained->tick > tick) {
      ++retained;
    }
    if ((retained == keys.rend() || retained->tick != tick) && !curve.KeyRemove(i)) {
      return false;
    }
  }
  int i = first;
  for (const auto& key : keys) {
    FBTime time(key.tick);
    if (i >= curve.Keys.GetCount() || curve.KeyGetTime(i).Get() != key.tick) {
      if (curve.KeyAdd(time, key.value, key.interpolation, key.mode) != i) {
        return false;
      }
    } else if (curve.KeyGetValue(i) != key.value) {
      curve.KeySetValue(i, key.value);
    }
    if (curve.KeyGetInterpolation(i) != key.interpolation) {
      curve.KeySetInterpolation(i, key.interpolation);
    }
    if (curve.KeyGetTangentMode(i) != key.mode) {
      curve.KeySetTangentMode(i, key.mode);
    }
    if (key.interpolation == kFBInterpolationConstant && curve.KeyGetTangentConstantMode(i) != key.constant) {
      curve.KeySetTangentConstantMode(i, key.constant);
    }
    if (key.interpolation == kFBInterpolationCustom && curve.KeyGetTangentCustomIndex(i) != key.custom) {
      curve.KeySetTangentCustomIndex(i, key.custom);
    }
    curve.KeySetSelected(i, key.selected);
    curve.KeySetMarkedForManipulation(i, key.marked);
    ++i;
  }
  i = first;
  for (const auto& key : keys) {
    restoreHandles(curve, i++, key);
  }
  for (const auto& key : neighbors) {
    restoreHandles(curve, lowerBound(curve, key.tick), key);
  }
  return true;
}

VCamRecordRange recordRange(FBCamera* camera, FBTake* take, FBTime start, FBTime stop) {
  return {camera, take, take->GetLayer(take->GetCurrentLayer()), start, stop};
}

// FCurves belong to a particular animation layer. Restore the artist's active
// take and layer after manual cleanup, undo, or redo on an earlier recording.
class TakeScope {
public:
  explicit TakeScope(const VCamRecordRange& range)
      : take_(range.take()), previousTake_(system_.CurrentTake) {
    if (previousTake_ != take_) {
      system_.CurrentTake = take_;
    }
    previousLayer_ = take_->GetCurrentLayer();
    const int layer = range.layer->GetLayerIndex();
    if (previousLayer_ != layer) {
      take_->SetCurrentLayer(layer);
    }
  }
  ~TakeScope() {
    if (previousLayer_ != take_->GetCurrentLayer()) {
      take_->SetCurrentLayer(previousLayer_);
    }
    if (previousTake_ != take_) {
      system_.CurrentTake = previousTake_;
    }
  }
private:
  FBSystem& system_{FBSystem::TheOne()};
  FBTake* take_;
  FBTake* previousTake_;
  int previousLayer_{};
};

using CurveAxes = std::array<FBFCurve*, 3>;

CurveAxes getCurves(FBAnimationNode* node) {
  CurveAxes axes{};
  if (node && node->Nodes.GetCount() == 3) {
    for (int i = 0; i < 3; ++i) {
      axes[i] = node->Nodes[i]->FCurve;
    }
  }
  return axes;
}

struct Samples {
  std::array<AxisKeys, 3> raw;
  std::vector<Tick> ticks;
  std::vector<Keyframe3D> keys;
};

Samples sampleRange(const CurveAxes& axes, const FBVector3d& staticValue, const VCamRecordRange& range) {
  Samples result;
  for (int axis = 0; axis < 3; ++axis) {
    auto* curve = axes[axis];
    if (!curve) {
      continue;
    }
    result.raw[axis] = readAxis(*curve, range);
    for (const auto& key : result.raw[axis]) {
      result.ticks.push_back(key.tick);
    }
  }
  std::ranges::sort(result.ticks);
  result.ticks.erase(std::unique(result.ticks.begin(), result.ticks.end()), result.ticks.end());
  std::array<std::size_t, 3> indices{};
  for (Tick tick : result.ticks) {
    FBTime time(tick);
    Keyframe3D key{FBTime(tick - result.ticks.front()).GetSecondDouble()};
    for (int axis = 0; axis < 3; ++axis) {
      const auto& raw = result.raw[axis];
      auto& i = indices[axis];
      if (i < raw.size() && raw[i].tick == tick) {
        key.value[axis] = raw[i++].value;
      } else if (axes[axis]) {
        // Even an empty FCurve evaluates to its layer-local constant value.
        key.value[axis] = axes[axis]->Evaluate(time);
      } else {
        key.value[axis] = staticValue[axis];
      }
    }
    result.keys.push_back(key);
  }
  return result;
}
}

struct CurveSnapshot {
  VCamRecordRange range;
  // Disengaged channels were never edited. An engaged empty channel had no keys.
  std::array<std::optional<AxisKeys>, 6> axes;

  bool apply() const {
    if (!range.valid()) {
      return false;
    }
    TakeScope scope(range);
    const auto pos = getCurves(range.camera->Translation.GetAnimationNode(range.take()));
    const auto rot = getCurves(range.camera->Rotation.GetAnimationNode(range.take()));
    const std::array curves{pos[0], pos[1], pos[2], rot[0], rot[1], rot[2]};
    for (int i = 0; i < 6; ++i) {
      if (axes[i] && !curves[i]) {
        return false;
      }
    }
    for (int i = 0; i < 6; ++i) {
      if (axes[i] && !writeAxis(*curves[i], range.start.Get(), range.stop.Get(), *axes[i])) {
        return false;
      }
    }
    return true;
  }
};

namespace {
using Snapshot = std::shared_ptr<const CurveSnapshot>;
class VCamCurveCleanupUndo : public FBUndo {
public:
  VCamCurveCleanupUndo(Snapshot before, Snapshot after, const char* name)
      : before_(std::move(before)), after_(std::move(after)), name_(name) {}
  void Undo() override { before_->apply(); }
  void Redo() override { after_->apply(); }
  const char* GetName() override { return name_; }
private:
  Snapshot before_, after_;
  const char* name_;
};

bool applyTransaction(const Snapshot& before, const Snapshot& after, const char* name) {
  auto& manager = FBUndoManager::TheOne();
  const bool ownTransaction = !manager.TransactionIsOpen();
  if (ownTransaction && !manager.TransactionBegin(name)) {
    return false;
  }
  bool ok = after->apply();
  if (ok) {
    auto undo = std::make_unique<VCamCurveCleanupUndo>(before, after, name);
    ok = manager.TransactionAdd(undo.get());
    if (ok) {
      undo.release(); // TransactionAdd transfers ownership to MotionBuilder.
    }
  }
  if (!ok) {
    before->apply();
  }
  if (ownTransaction) {
    if (!manager.TransactionEnd()) {
      before->apply();
      return false;
    }
  }
  return ok;
}

void planEdits(const Samples& input, const std::vector<Keyframe3D>& output, int base, bool reduce,
               CurveSnapshot& before, CurveSnapshot& after) {
  const bool reduced = output.size() < input.keys.size();
  for (int axis = 0; axis < 3; ++axis) {
    auto axisValue = [axis](const Keyframe3D& key) { return key.value[axis]; };
    if (!reduce && std::ranges::equal(input.keys, output, {}, axisValue, axisValue)) {
      continue;
    }
    const auto& raw = input.raw[axis];
    AxisKeys edited;
    std::size_t sample = 0, original = 0;
    bool changed = raw.size() != output.size();
    for (const auto& key : output) {
      while (input.keys[sample].timeSec != key.timeSec) {
        ++sample;
      }
      const Tick tick = input.ticks[sample++];
      while (original < raw.size() && raw[original].tick < tick) {
        ++original;
      }
      const bool existing = original < raw.size() && raw[original].tick == tick;
      CurveKey result;
      if (existing) {
        result = raw[original];
      }
      result.tick = tick;
      result.value = static_cast<float>(key.value[axis]);
      // RDP's error bound is relative to linear interpolation. Preserve the
      // outgoing segment of the final key where it joins the artist's next key.
      if (reduced && sample < input.keys.size()) {
        result.interpolation = kFBInterpolationLinear;
      }
      if (!existing || result.value != raw[original].value || result.interpolation != raw[original].interpolation) {
        changed = true;
      }
      edited.push_back(result);
    }
    if (changed) {
      before.axes[base + axis] = raw;
      after.axes[base + axis] = std::move(edited);
    }
  }
}

template<void (ORDeviceVCam::*Action)()>
void invokeAction(HIObject object, bool pressed) {
  if (pressed) {
    (static_cast<ORDeviceVCam*>(FBGetFBComponent(object))->*Action)();
  }
}
}

void ORDeviceVCam::publishCleanupProperties() {
  FBPropertyPublish(this, AutoCleanupCurves, "AutoCleanupCurves", nullptr, nullptr);
  FBPropertyPublish(this, CleanupUnwrapEuler, "CleanupUnwrapEuler", nullptr, nullptr);
  FBPropertyPublish(this, CleanupSmooth, "CleanupSmooth", nullptr, nullptr);
  FBPropertyPublish(this, CleanupSmoothWindow, "CleanupSmoothWindow", nullptr, nullptr);
  FBPropertyPublish(this, CleanupReduceKeys, "CleanupReduceKeys", nullptr, nullptr);
  FBPropertyPublish(this, CleanupPosTolerance, "CleanupPosTolerance", nullptr, nullptr);
  FBPropertyPublish(this, CleanupRotTolerance, "CleanupRotTolerance", nullptr, nullptr);
  FBPropertyPublish(this, CleanLastRec, "Clean Last Rec", nullptr, invokeAction<&ORDeviceVCam::cleanupLastRecordedRange>);
  FBPropertyPublish(this, CleanFullTake, "Clean Full Take", nullptr, invokeAction<&ORDeviceVCam::cleanupFullTake>);
  FBPropertyPublish(this, CleanLoopRange, "Clean Loop Range", nullptr, invokeAction<&ORDeviceVCam::cleanupLoopRange>);
  FBPropertyPublish(this, RestoreRaw, "Restore Raw", nullptr, invokeAction<&ORDeviceVCam::restoreRaw>);
  CleanupSmoothWindow.SetMinMax(0, 0.5, true, true);
  CleanupPosTolerance.SetMinMax(0, 10, true, true);
  CleanupRotTolerance.SetMinMax(0, 10, true, true);
  const vcam::CurveCleanupConfig defaults;
  AutoCleanupCurves = true;
  CleanupUnwrapEuler = defaults.unwrapEuler;
  CleanupSmooth = defaults.smoothCurves;
  CleanupSmoothWindow = defaults.smoothWindowSec;
  CleanupReduceKeys = defaults.reduceKeys;
  CleanupPosTolerance = defaults.posToleranceCm;
  CleanupRotTolerance = defaults.rotToleranceDeg;
}

void ORDeviceVCam::trackRecordedKey(FBCamera* target, FBTake* take, FBTime time) {
  auto* layer = take->GetLayer(take->GetCurrentLayer());
  if (activeRecordHasKeys_ && (activeRecordRange_.camera() != target || activeRecordRange_.take() != take ||
                               activeRecordRange_.layer() != layer)) {
    finishRecording();
  }
  if (!activeRecordHasKeys_) {
    activeRecordRange_ = recordRange(target, take, time, time);
    activeRecordHasKeys_ = true;
  } else {
    activeRecordRange_.start = FBTime(std::min(activeRecordRange_.start.Get(), time.Get()));
    activeRecordRange_.stop = FBTime(std::max(activeRecordRange_.stop.Get(), time.Get()));
  }
}

void ORDeviceVCam::finishRecording() {
  if (activeRecordHasKeys_) {
    lastRecordRange_ = activeRecordRange_;
    activeRecordHasKeys_ = false;
    if (AutoCleanupCurves && lastRecordRange_.start.Get() < lastRecordRange_.stop.Get()) {
      cleanupLastRecordedRange();
    }
  }
}

void ORDeviceVCam::cleanupLastRecordedRange() {
  cleanupRange(lastRecordRange_);
}

void ORDeviceVCam::cleanupFullTake() {
  cleanupRange(recordRange(camera(), system_.CurrentTake, FBTime::MinusInfinity, FBTime::Infinity));
}

void ORDeviceVCam::cleanupLoopRange() {
  cleanupRange(recordRange(camera(), system_.CurrentTake, player_.LoopStart, player_.LoopStop));
}

void ORDeviceVCam::cleanupRange(const VCamRecordRange& range) {
  if (!range.valid() || range.layer->Lock) {
    cleanupSummary_ = "Select an unlocked camera animation layer.";
    return;
  }
  TakeScope scope(range);
  auto& target = *range.camera();
  const auto pos = sampleRange(getCurves(target.Translation.GetAnimationNode(range.take())), target.Translation, range);
  const auto rot = sampleRange(getCurves(target.Rotation.GetAnimationNode(range.take())), target.Rotation, range);
  if (pos.keys.empty() && rot.keys.empty()) {
    cleanupSummary_ = "No camera keys in range.";
    return;
  }
  auto posKeys = pos.keys;
  auto rotKeys = rot.keys;
  vcam::CurveCleanupConfig config{CleanupUnwrapEuler, CleanupSmooth, CleanupSmoothWindow,
                                  CleanupReduceKeys, CleanupPosTolerance, CleanupRotTolerance};
  // Cyclic permutation of XYZ preserves handedness and covers all six Euler orders.
  int firstAxis = 0;
  const auto order = target.RotationActive ? FBModelRotationOrder(target.RotationOrder) : kFBEulerXYZ;
  switch (order) {
    case kFBEulerYZX:
    case kFBEulerYXZ:
      firstAxis = 1;
      break;
    case kFBEulerZXY:
    case kFBEulerZYX:
      firstAxis = 2;
      break;
    case kFBSphericXYZ:
      if (config.unwrapEuler && !rotKeys.empty()) {
        cleanupSummary_ = "Euler unwrap requires an Euler rotation order.";
        return;
      }
      break;
    default:
      break;
  }
  if (order == kFBEulerXYZ || order == kFBEulerYZX || order == kFBEulerZXY) {
    config.eulerOrder = vcam::EulerOrder::XYZ;
  }
  for (auto& key : rotKeys) {
    std::rotate(key.value.begin(), key.value.begin() + firstAxis, key.value.end());
  }
  const auto stats = vcam::cleanupCameraCurves(posKeys, rotKeys, config);
  for (auto& key : rotKeys) {
    std::rotate(key.value.rbegin(), key.value.rbegin() + firstAxis, key.value.rend());
  }
  auto before = std::make_shared<CurveSnapshot>();
  auto after = std::make_shared<CurveSnapshot>();
  before->range = range;
  if (range.start.Get() == FBTime::MinusInfinity.Get() && range.stop.Get() == FBTime::Infinity.Get()) {
    // A subsequent raw restore should not delete animation appended to the take.
    Tick start = range.stop.Get(), stop = range.start.Get();
    for (const auto* samples : {&pos, &rot}) {
      if (!samples->ticks.empty()) {
        start = std::min(start, samples->ticks.front());
        stop = std::max(stop, samples->ticks.back());
      }
    }
    before->range.start = FBTime(start);
    before->range.stop = FBTime(stop);
  }
  after->range = before->range;
  planEdits(pos, posKeys, 0, config.reduceKeys && config.posToleranceCm > 0 && pos.keys.size() >= 3, *before, *after);
  planEdits(rot, rotKeys, 3, config.reduceKeys && config.rotToleranceDeg > 0 && rot.keys.size() >= 3, *before, *after);
  if (std::ranges::any_of(after->axes, [](const auto& axis) { return axis.has_value(); })) {
    if (!applyTransaction(before, after, "VCam Curve Cleanup")) {
      cleanupSummary_ = "Could not apply curve cleanup.";
      return;
    }
    lastCleanupBackup_ = before;
  }
  cleanupSummary_ = std::format("Unwrapped {} flips, {} -> {} keys", stats.flipsFixed,
      stats.inputPosKeys + stats.inputRotKeys, stats.outputPosKeys + stats.outputRotKeys);
}

bool ORDeviceVCam::hasCleanupBackup() const {
  return lastCleanupBackup_ && lastCleanupBackup_->range.valid();
}

void ORDeviceVCam::restoreRaw() {
  if (!hasCleanupBackup() || lastCleanupBackup_->range.layer->Lock) {
    cleanupSummary_ = "No editable raw backup.";
    return;
  }
  const auto& backup = *lastCleanupBackup_;
  TakeScope scope(backup.range);
  auto current = std::make_shared<CurveSnapshot>();
  current->range = backup.range;
  auto* target = backup.range.camera();
  for (int group = 0; group < 2; ++group) {
    auto& property = group == 0 ? target->Translation : target->Rotation;
    const auto axes = getCurves(property.GetAnimationNode(backup.range.take()));
    for (int axis = 0; axis < 3; ++axis) {
      const int index = group * 3 + axis;
      if (backup.axes[index] && axes[axis]) {
        current->axes[index] = readAxis(*axes[axis], backup.range);
      }
    }
  }
  if (applyTransaction(current, lastCleanupBackup_, "VCam Restore Raw")) {
    cleanupSummary_ = "Restored raw camera keys.";
  } else {
    cleanupSummary_ = "Could not restore raw camera keys.";
  }
}
