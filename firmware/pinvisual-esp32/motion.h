// Moves continuous-rotation servo pins without blocking (see firmware/README.md).
//
// Plain C++ with no Arduino or ESP32 code, so it is unit tested on a computer
// (firmware/test/motion_test.cpp). The sketch calls start() with the target
// positions, then tick() from loop() until it reports the move finished.
//
// A continuous-rotation servo has no position feedback, so a pin's position is
// tracked by how long it has spun:
//   - changed pins move one column at a time, up to `batchSize` from the same column together,
//     with a pause between groups (this limits the current drawn from the servo supply);
//   - a raised pin remembers how long it must spin back down (the lower time when it was raised);
//   - a pin whose move was cut short by a write failure is marked unknown, and the output stays
//     unavailable until the pins are lowered by hand and markAllLowered() is called.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace pinvisual {

constexpr size_t kMaxPins = 64;

// What sends pulses to the servos (the PCA9685 or a GPIO pin, or a fake in tests).
class ServoDriver {
 public:
  virtual ~ServoDriver() = default;
  // Start sending `us` microsecond pulses to `pin`. False when the write failed.
  virtual bool pulse(size_t pin, uint16_t us) = 0;
  // Stop sending pulses to `pin` (the servo stops). False when the write failed.
  virtual bool stop(size_t pin) = 0;
};

struct MotionSettings {
  uint8_t rows;
  uint8_t cols;
  // Pins [firstPin, pinLimit) are driven; others are ignored (direct GPIO mode drives one pin).
  size_t firstPin;
  size_t pinLimit;
  uint16_t upUs;
  uint16_t downUs;
  // Per-pin neutral correction in microseconds, added to both pulse widths. May be null.
  const int16_t* trimUs;
  uint32_t raiseMs;
  uint32_t lowerMs;
  size_t batchSize;
  uint32_t batchPauseMs;
};

class Motion {
 public:
  enum class Start : uint8_t { kDone, kStarted, kBusy, kUnavailable, kFault };
  enum class Tick : uint8_t { kIdle, kMoving, kFinished, kFault };

  Motion(const MotionSettings& settings, ServoDriver& driver);

  // After the driver hardware starts (or restarts): stop every pin. True when the output is usable.
  bool hardwareReady();

  // Begin moving to `target` (one bool per grid pin, row order). kDone when nothing needed to move.
  Start start(const bool* target, uint32_t nowMs);
  // Call often while moving. Reports kFinished or kFault once, when the move ends.
  Tick tick(uint32_t nowMs);
  // Milliseconds until tick() has work to do (0 when overdue), or `idleMs` when not moving.
  uint32_t msUntilNextEvent(uint32_t nowMs, uint32_t idleMs) const;

  // Retry stops that failed. Returns true when no stop is pending.
  bool retryStops();

  // The pins were lowered by hand: forget the tracked positions. Only while not moving.
  bool markAllLowered();

  bool moving() const { return phase_ != Phase::kIdle; }
  bool available() const { return hardwareOk_ && unknownCount() == 0; }
  bool hardwareOk() const { return hardwareOk_; }
  bool raised(size_t pin) const { return lowerForMs_[pin] != 0; }
  bool unknown(size_t pin) const { return unknown_[pin]; }
  size_t unknownCount() const;

  uint32_t raiseMs() const { return raiseMs_; }
  uint32_t lowerMs() const { return lowerMs_; }
  void setRaiseMs(uint32_t ms) { raiseMs_ = ms; }
  // Applies to pins raised from now on. A pin that is up lowers for the time it was raised with.
  void setLowerMs(uint32_t ms) { lowerMs_ = ms; }

 private:
  enum class Phase : uint8_t { kIdle, kPause, kRunning };

  uint16_t pulseFor(size_t pin, bool up) const;
  bool startBatch(uint32_t nowMs);
  Tick fault();

  const MotionSettings s_;
  ServoDriver& driver_;
  bool hardwareOk_ = false;
  uint32_t raiseMs_;
  uint32_t lowerMs_;

  // Zero means lowered. A raised pin stores how long it must spin to lower.
  uint32_t lowerForMs_[kMaxPins]{};
  bool unknown_[kMaxPins]{};
  bool stopPending_[kMaxPins]{};

  // The move in progress: changed pins in the order they move.
  bool target_[kMaxPins]{};
  size_t order_[kMaxPins]{};
  size_t orderCount_ = 0;
  size_t next_ = 0;
  Phase phase_ = Phase::kIdle;
  uint32_t pauseFrom_ = 0;

  // The group of pins spinning now.
  struct Running {
    size_t pin;
    uint32_t startedAt;
    uint32_t durationMs;
    bool done;
  };
  Running batch_[kMaxPins]{};
  size_t batchCount_ = 0;
};

}  // namespace pinvisual
