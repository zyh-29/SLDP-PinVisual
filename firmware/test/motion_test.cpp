// Tests for the positional servo moves, run on a computer (no ESP32 needed):
//   npm run test:firmware
#include <stdio.h>

#include <string>
#include <vector>

#include "../pinvisual-esp32/motion.h"

using namespace pinvisual;

static int failures = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      printf("  FAILED line %d: %s\n", __LINE__, #cond);               \
      failures++;                                                      \
    }                                                                  \
  } while (0)

// Records every pulse and stop with the time it happened.
struct FakeDriver : ServoDriver {
  uint32_t now = 0;
  std::vector<std::string> log;
  int failPulseAt = -1;  // fail the nth pulse (0-based)
  int failStops = 0;     // fail this many stops
  int pulses = 0;
  bool pulse(size_t pin, uint16_t us) override {
    if (pulses++ == failPulseAt) return false;
    log.push_back(std::to_string(now) + " go " + std::to_string(pin + 1) + " " + std::to_string(us));
    return true;
  }
  bool stop(size_t pin) override {
    if (failStops > 0) {
      failStops--;
      return false;
    }
    log.push_back(std::to_string(now) + " stop " + std::to_string(pin + 1));
    return true;
  }
};

// Pin 5 is level at 1600 us; pin 9 raises with a shorter pulse.
static const int16_t kLevel[9] = {1500, 1500, 1500, 1500, 1600, 1500, 1500, 1500, 1500};
static const int8_t kDir[9] = {1, 1, 1, 1, 1, 1, 1, 1, -1};

// Up 1500 + 360 = 1860, down 1500 - 250 = 1250. Raise 300 ms, lower 250 ms, 2 per group, 100 ms between groups.
static MotionSettings settings3x3() {
  return {3, 3, 0, 9, kLevel, kDir, 360, 250, 500, 2500, 300, 250, 2, 100, true};
}

// Ticks once per millisecond until the move ends; returns the time it ended.
static uint32_t run(Motion& m, FakeDriver& d, Motion::Tick* result = nullptr) {
  Motion::Tick t = Motion::Tick::kMoving;
  while (t == Motion::Tick::kMoving) {
    d.now++;
    t = m.tick(d.now);
  }
  if (result) *result = t;
  return d.now;
}

static Motion::Start start(Motion& m, FakeDriver& d, std::vector<int> raised) {
  bool t[9] = {};
  for (int i : raised) t[i] = true;
  return m.start(t, d.now);
}

// Ready, then the power-up move that lowers every pin.
static void ready(Motion& m, FakeDriver& d) {
  m.hardwareReady();
  start(m, d, {});
  run(m, d);
  d.log.clear();
}

static void test(const char* name, void (*fn)()) {
  const int before = failures;
  fn();
  printf("%s %s\n", failures == before ? "ok  " : "FAIL", name);
}

int main() {
  test("nothing moves before the hardware is ready", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    CHECK(start(m, d, {0}) == Motion::Start::kUnavailable);
    CHECK(m.hardwareReady());
    CHECK(d.log.size() == 9);  // every pin's pulses stopped
    CHECK(m.unknownCount() == 9);
  });

  test("the first move drives every pin, even ones already meant to be down", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    m.hardwareReady();
    d.log.clear();
    CHECK(start(m, d, {}) == Motion::Start::kStarted);
    run(m, d);
    CHECK(d.log.size() == 9);
    CHECK(d.log[0] == "0 go 1 1250");
    CHECK(m.unknownCount() == 0);
    for (int i = 0; i < 9; i++) CHECK(!m.raised(i));
  });

  test("one pin raises to level + up swing and holds (no stop)", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    ready(m, d);
    const uint32_t from = d.now;
    CHECK(start(m, d, {0}) == Motion::Start::kStarted);
    CHECK(m.msUntilNextEvent(d.now, 5) == 300);
    Motion::Tick r;
    CHECK(run(m, d, &r) - from == 300 && r == Motion::Tick::kFinished);
    CHECK(d.log.size() == 1 && d.log[0].find("go 1 1860") != std::string::npos);
    CHECK(m.raised(0) && !m.moving());
  });

  test("each pin uses its own level and direction", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    CHECK(m.pulseFor(4, true) == 1960 && m.pulseFor(4, false) == 1350);  // level 1600
    CHECK(m.pulseFor(8, true) == 1140 && m.pulseFor(8, false) == 1750);  // shorter pulse raises
  });

  test("lowering uses the down swing and the lower time", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    ready(m, d);
    start(m, d, {8});
    run(m, d);
    d.log.clear();
    const uint32_t from = d.now;
    CHECK(start(m, d, {}) == Motion::Start::kStarted);
    CHECK(run(m, d) - from == 250);
    CHECK(d.log == (std::vector<std::string>{std::to_string(from) + " go 9 1750"}));
    CHECK(!m.raised(8));
  });

  test("same pattern again: nothing moves", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    ready(m, d);
    start(m, d, {0, 1});
    run(m, d);
    d.log.clear();
    CHECK(start(m, d, {0, 1}) == Motion::Start::kDone);
    CHECK(d.log.empty());
  });

  test("full grid: column by column, two at a time, 100 ms between groups", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    ready(m, d);
    const uint32_t from = d.now;
    start(m, d, {0, 1, 2, 3, 4, 5, 6, 7, 8});
    // 6 groups of 300 ms and 5 pauses of 100 ms.
    CHECK(run(m, d) - from == 6 * 300 + 5 * 100);
    CHECK(d.log[0].find("go 1 1860") != std::string::npos && d.log[1].find("go 4 1860") != std::string::npos);
    CHECK(d.log[2] == std::to_string(from + 400) + " go 7 1860");  // the third pin of the left column moves alone
    CHECK(d.log[3] == std::to_string(from + 800) + " go 2 1860");
    for (int i = 0; i < 9; i++) CHECK(m.raised(i));
  });

  test("busy while moving", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    ready(m, d);
    start(m, d, {0});
    CHECK(start(m, d, {1}) == Motion::Start::kBusy);
    CHECK(!m.forgetPositions());
    CHECK(!m.nudge(1, 1500));
  });

  test("a failed pulse: its group goes limp and is driven again after recovery", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    ready(m, d);
    d.failPulseAt = d.pulses + 1;  // the second pin of the first group
    CHECK(start(m, d, {0, 3}) == Motion::Start::kFault);
    CHECK(m.unknown(0) && m.unknown(3) && m.unknownCount() == 2);
    CHECK(!m.available() && !m.hardwareOk());
    CHECK(d.log.back().find("stop") != std::string::npos);  // the started servo is stopped
    CHECK(start(m, d, {}) == Motion::Start::kUnavailable);
    CHECK(m.hardwareReady() && m.available());  // driver back: every pin is driven by the next move
    d.log.clear();
    CHECK(start(m, d, {0}) == Motion::Start::kStarted);
    run(m, d);
    CHECK(d.log.size() == 9 && m.raised(0) && m.unknownCount() == 0);
  });

  test("not holding: pulses stop once the servo has arrived", [] {
    FakeDriver d;
    MotionSettings s = settings3x3();
    s.holdAfterMove = false;
    Motion m(s, d);
    ready(m, d);
    const uint32_t from = d.now;
    start(m, d, {0});
    run(m, d);
    CHECK(d.log == (std::vector<std::string>{std::to_string(from) + " go 1 1860", std::to_string(from + 300) + " stop 1"}));
  });

  test("a failed stop (not holding) is retried until it works", [] {
    FakeDriver d;
    MotionSettings s = settings3x3();
    s.holdAfterMove = false;
    Motion m(s, d);
    ready(m, d);
    start(m, d, {0, 1});
    d.failStops = 2;  // the timed stop, and the retry in the fault handler
    Motion::Tick r;
    run(m, d, &r);
    CHECK(r == Motion::Tick::kFault && m.unknown(0));
    CHECK(m.retryStops());
    CHECK(d.log.back().find("stop 1") != std::string::npos);
  });

  test("calibration: nudge, set level, flip, swings", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    ready(m, d);
    CHECK(m.nudge(2, 1620) && d.log.back() == std::to_string(d.now) + " go 3 1620");
    CHECK(m.unknown(2));
    CHECK(m.nudge(2, 9000) && d.log.back().find("go 3 2500") != std::string::npos);  // clamped
    m.setLevelUs(2, 1620);
    m.flipUpDir(2);
    m.setUpSwingUs(300);
    CHECK(m.pulseFor(2, true) == 1320 && m.pulseFor(2, false) == 1870);
    d.log.clear();
    CHECK(start(m, d, {}) == Motion::Start::kStarted);  // the nudged pin is driven again
    run(m, d);
    CHECK(d.log.size() == 1 && d.log[0].find("go 3 1870") != std::string::npos && !m.unknown(2));
  });

  test("direct GPIO mode drives only the test pin", [] {
    FakeDriver d;
    MotionSettings s = settings3x3();
    s.firstPin = 0;
    s.pinLimit = 1;
    Motion m(s, d);
    CHECK(m.hardwareReady() && d.log.size() == 1);
    d.log.clear();
    start(m, d, {0, 4, 8});
    run(m, d);
    CHECK(d.log == (std::vector<std::string>{"0 go 1 1860"}));
  });

  test("timing survives the millisecond counter wrapping", [] {
    FakeDriver d;
    d.now = 0xFFFFFF00u;
    Motion m(settings3x3(), d);
    m.hardwareReady();
    start(m, d, {0});
    const uint32_t from = d.now;
    run(m, d);
    // All 9 pins move (first move after power-up): 6 groups, raise 300 for pin 1's group, lower 250 for the rest.
    CHECK(d.now - from == 300 + 5 * 250 + 5 * 100);
  });

  printf(failures ? "\n%d check(s) failed\n" : "\nAll firmware motion tests passed\n", failures);
  return failures ? 1 : 0;
}
