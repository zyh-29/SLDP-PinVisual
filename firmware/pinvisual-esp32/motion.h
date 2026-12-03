// Moves 180-degree (positional) servo pins without blocking (see firmware/README.md).
//
// Plain C++ with no Arduino or ESP32 code, so it is unit tested on a computer
// (firmware/test/motion_test.cpp). The sketch calls start() with the target
// positions, then tick() from loop() until it reports the move finished.
//
// A positional servo turns to the angle its pulse width asks for and holds it, so a pin's position is set by the
// pulse, not by how long the servo runs:
//   - every pin has its own level pulse (the horn horizontal, pointing at its pin) and up direction. Up is level
//     plus the up swing and down is level minus the down swing, so each horn swings around level whichever spline
//     tooth it was pushed onto;
//   - changed pins move one column at a time, up to `batchSize` from the same column together, with a pause between
//     groups (this limits the current drawn from the servo supply). A group is done after the servo travel time;
//   - a pin whose position is not known (at power-up, after a write failure, or after a calibration nudge) is marked
//     unknown and is driven again by the next move, so lowering every pin re-homes the board.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace pinvisual {

constexpr size_t kMaxPins = 64;

// What sends pulses to the servos (the PCA9685 or a GPIO pin, or a fake in tests).
class ServoDriver {
 public:
  virtual ~ServoDriver() = default;
  // Start sending `us` microsecond pulses to `pin` (a positional servo turns to that angle). False when the write
  // failed.
  virtual bool pulse(size_t pin, uint16_t us) = 0;
  // Stop sending pulses to `pin` (the servo goes limp). False when the write failed.
  virtual bool stop(size_t pin) = 0;
};

struct MotionSettings {
  uint8_t rows;
  uint8_t cols;
  // Pins [firstPin, pinLimit) are driven; others are ignored (direct GPIO mode drives one pin).
  size_t firstPin;
  size_t pinLimit;
  // Per pin, row order: the pulse that holds the horn level, and +1 when a longer pulse raises the pin (-1 when a
  // shorter one does). Copied at construction; change them later with the calibration setters.
  const int16_t* levelUs;
  const int8_t* upDir;
  // How far up and down swing from level, in microseconds (about 11 us per degree on a 180-degree servo).
  uint16_t upSwingUs;
  uint16_t downSwingUs;
  // Every pulse is clamped to this range.
  uint16_t minUs;
  uint16_t maxUs;
  // How long a servo takes to reach its new position.
  uint32_t raiseMs;
  uint32_t lowerMs;
  size_t batchSize;
  uint32_t batchPauseMs;
  // True: keep sending the pulse after the move so the servo holds its pin. False: stop the pulses (the servo goes
  // limp, which saves current but lets a raised pin sag).
  bool holdAfterMove;
};

class Motion {
 public:
  enum class Start : uint8_t { kDone, kStarted, kBusy, kUnavailable, kFault };
  enum class Tick : uint8_t { kIdle, kMoving, kFinished, kFault };

  Motion(const MotionSettings& settings, ServoDriver& driver);

  // After the driver hardware starts (or restarts): stop every pin's pulses and mark every pin unknown, so the next
  // move drives all of them. True when the output is usable.
  bool hardwareReady();

  // Begin moving to `target` (one bool per grid pin, row order). Changed pins and unknown pins move.
  // kDone when nothing needed to move.
  Start start(const bool* target, uint32_t nowMs);
  // Call often while moving. Reports kFinished or kFault once, when the move ends.
  Tick tick(uint32_t nowMs);
  // Milliseconds until tick() has work to do (0 when overdue), or `idleMs` when not moving.
  uint32_t msUntilNextEvent(uint32_t nowMs, uint32_t idleMs) const;

  // Retry stops that failed. Returns true when no stop is pending.
  bool retryStops();

  // Mark every pin unknown so the next move drives all of them. Only while not moving.
  bool forgetPositions();

  bool moving() const { return phase_ != Phase::kIdle; }
  bool available() const { return hardwareOk_; }
  bool hardwareOk() const { return hardwareOk_; }
  bool raised(size_t pin) const { return raised_[pin] && !unknown_[pin]; }
  bool unknown(size_t pin) const { return unknown_[pin]; }
  size_t unknownCount() const;

  uint32_t raiseMs() const { return raiseMs_; }
  uint32_t lowerMs() const { return lowerMs_; }
  void setRaiseMs(uint32_t ms) { raiseMs_ = ms; }
  void setLowerMs(uint32_t ms) { lowerMs_ = ms; }

  // ---- Calibration ----
  // The pulse that puts `pin` up or down with the current calibration.
  uint16_t pulseFor(size_t pin, bool up) const;
  int16_t levelUs(size_t pin) const { return levelUs_[pin]; }
  int8_t upDir(size_t pin) const { return upDir_[pin]; }
  uint16_t upSwingUs() const { return upSwingUs_; }
  uint16_t downSwingUs() const { return downSwingUs_; }
  // Changes take effect on the pin's next move.
  void setLevelUs(size_t pin, int16_t us) { levelUs_[pin] = us; }
  void flipUpDir(size_t pin) { upDir_[pin] = upDir_[pin] < 0 ? 1 : -1; }
  void setUpSwingUs(uint16_t us) { upSwingUs_ = us; }
  void setDownSwingUs(uint16_t us) { downSwingUs_ = us; }
  // Sends `us` to one pin straight away (to find its level). Only while not moving and the output is usable.
  // The pin becomes unknown, so the next move drives it again. False when refused or the write failed.
  bool nudge(size_t pin, uint16_t us);
  uint16_t clampUs(int us) const;

 private:
  enum class Phase : uint8_t { kIdle, kPause, kRunning };

  bool startBatch(uint32_t nowMs);
  Tick fault();

  const MotionSettings s_;
  ServoDriver& driver_;
  bool hardwareOk_ = false;
  uint32_t raiseMs_;
  uint32_t lowerMs_;

  int16_t levelUs_[kMaxPins]{};
  int8_t upDir_[kMaxPins]{};
  uint16_t upSwingUs_;
  uint16_t downSwingUs_;

  bool raised_[kMaxPins]{};
  bool unknown_[kMaxPins]{};
  bool stopPending_[kMaxPins]{};

  // The move in progress: pins to move, in the order they move.
  bool target_[kMaxPins]{};
  size_t order_[kMaxPins]{};
  size_t orderCount_ = 0;
  size_t next_ = 0;
  Phase phase_ = Phase::kIdle;
  uint32_t pauseFrom_ = 0;

  // The group of pins moving now.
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
