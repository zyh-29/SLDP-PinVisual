#include "motion.h"

namespace pinvisual {

Motion::Motion(const MotionSettings& settings, ServoDriver& driver)
    : s_(settings),
      driver_(driver),
      raiseMs_(settings.raiseMs),
      lowerMs_(settings.lowerMs),
      upSwingUs_(settings.upSwingUs),
      downSwingUs_(settings.downSwingUs) {
  for (size_t pin = 0; pin < kMaxPins; ++pin) {
    const bool inGrid = pin < size_t{settings.rows} * settings.cols;
    levelUs_[pin] = inGrid && settings.levelUs ? settings.levelUs[pin] : 1500;
    upDir_[pin] = inGrid && settings.upDir && settings.upDir[pin] < 0 ? -1 : 1;
    unknown_[pin] = true;  // nothing is known until the first move drives the pin
  }
}

uint16_t Motion::clampUs(int us) const {
  if (us < s_.minUs) return s_.minUs;
  if (us > s_.maxUs) return s_.maxUs;
  return static_cast<uint16_t>(us);
}

uint16_t Motion::pulseFor(size_t pin, bool up) const {
  const int swing = up ? upSwingUs_ : -static_cast<int>(downSwingUs_);
  return clampUs(levelUs_[pin] + upDir_[pin] * swing);
}

size_t Motion::unknownCount() const {
  size_t n = 0;
  for (size_t pin = s_.firstPin; pin < s_.pinLimit; ++pin) n += unknown_[pin];
  return n;
}

bool Motion::retryStops() {
  bool clear = true;
  for (size_t pin = s_.firstPin; pin < s_.pinLimit; ++pin) {
    if (!stopPending_[pin]) continue;
    stopPending_[pin] = !driver_.stop(pin);
    if (stopPending_[pin]) clear = false;
  }
  return clear;
}

bool Motion::hardwareReady() {
  if (moving()) return false;
  for (size_t pin = s_.firstPin; pin < s_.pinLimit; ++pin) {
    stopPending_[pin] = true;
    unknown_[pin] = true;
  }
  hardwareOk_ = retryStops();
  return hardwareOk_;
}

bool Motion::forgetPositions() {
  if (moving()) return false;
  for (size_t pin = s_.firstPin; pin < s_.pinLimit; ++pin) unknown_[pin] = true;
  return true;
}

bool Motion::nudge(size_t pin, uint16_t us) {
  if (moving() || !available() || pin < s_.firstPin || pin >= s_.pinLimit) return false;
  unknown_[pin] = true;
  stopPending_[pin] = false;
  if (driver_.pulse(pin, clampUs(us))) return true;
  stopPending_[pin] = true;
  retryStops();
  hardwareOk_ = false;
  return false;
}

Motion::Start Motion::start(const bool* target, uint32_t nowMs) {
  if (moving()) return Start::kBusy;
  if (!available()) return Start::kUnavailable;

  orderCount_ = 0;
  for (size_t col = 0; col < s_.cols; ++col) {
    for (size_t row = 0; row < s_.rows; ++row) {
      const size_t pin = row * s_.cols + col;
      if (pin < s_.firstPin || pin >= s_.pinLimit) continue;
      target_[pin] = target[pin];
      if (unknown_[pin] || target_[pin] != raised_[pin]) order_[orderCount_++] = pin;
    }
  }
  if (orderCount_ == 0) return Start::kDone;

  next_ = 0;
  if (!startBatch(nowMs)) {
    fault();
    return Start::kFault;
  }
  return Start::kStarted;
}

bool Motion::startBatch(uint32_t nowMs) {
  const size_t column = order_[next_] % s_.cols;
  batchCount_ = 0;
  while (next_ < orderCount_ && batchCount_ < s_.batchSize && order_[next_] % s_.cols == column) {
    const size_t pin = order_[next_++];
    const bool up = target_[pin];
    batch_[batchCount_++] = {pin, nowMs, up ? raiseMs_ : lowerMs_, false};
    unknown_[pin] = true;  // until the servo has had time to arrive
    if (!driver_.pulse(pin, pulseFor(pin, up))) return false;
  }
  phase_ = Phase::kRunning;
  return true;
}

Motion::Tick Motion::fault() {
  // Servos in the failed group may be half way: send no more pulses to them (they go limp) and drive them again
  // on the next move.
  for (size_t i = 0; i < batchCount_; ++i) {
    if (batch_[i].done) continue;
    unknown_[batch_[i].pin] = true;
    stopPending_[batch_[i].pin] = true;
  }
  retryStops();
  batchCount_ = 0;
  hardwareOk_ = false;
  phase_ = Phase::kIdle;
  return Tick::kFault;
}

Motion::Tick Motion::tick(uint32_t nowMs) {
  if (phase_ == Phase::kIdle) return Tick::kIdle;

  if (phase_ == Phase::kPause) {
    if (nowMs - pauseFrom_ < s_.batchPauseMs) return Tick::kMoving;
    return startBatch(nowMs) ? Tick::kMoving : fault();
  }

  bool allDone = true;
  for (size_t i = 0; i < batchCount_; ++i) {
    Running& r = batch_[i];
    if (r.done) continue;
    if (nowMs - r.startedAt < r.durationMs) {
      allDone = false;
      continue;
    }
    if (!s_.holdAfterMove) {
      stopPending_[r.pin] = !driver_.stop(r.pin);
      if (stopPending_[r.pin]) return fault();
    }
    r.done = true;
    raised_[r.pin] = target_[r.pin];
    unknown_[r.pin] = false;
  }
  if (!allDone) return Tick::kMoving;

  batchCount_ = 0;
  if (next_ < orderCount_) {
    phase_ = Phase::kPause;
    pauseFrom_ = nowMs;
    return Tick::kMoving;
  }
  phase_ = Phase::kIdle;
  return Tick::kFinished;
}

uint32_t Motion::msUntilNextEvent(uint32_t nowMs, uint32_t idleMs) const {
  if (phase_ == Phase::kIdle) return idleMs;
  if (phase_ == Phase::kPause) {
    const uint32_t elapsed = nowMs - pauseFrom_;
    return elapsed >= s_.batchPauseMs ? 0 : s_.batchPauseMs - elapsed;
  }
  uint32_t soonest = UINT32_MAX;
  for (size_t i = 0; i < batchCount_; ++i) {
    const Running& r = batch_[i];
    if (r.done) continue;
    const uint32_t elapsed = nowMs - r.startedAt;
    const uint32_t left = elapsed >= r.durationMs ? 0 : r.durationMs - elapsed;
    if (left < soonest) soonest = left;
  }
  return soonest;
}

}  // namespace pinvisual
