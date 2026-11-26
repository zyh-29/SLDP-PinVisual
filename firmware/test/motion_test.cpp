// Tests for the servo move timing, run on a computer (no ESP32 needed):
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

static const int16_t kTrim[9] = {0, 0, 0, 0, 10, 0, 0, 0, -5};

static MotionSettings settings3x3() { return {3, 3, 0, 9, 1400, 1600, kTrim, 350, 300, 2, 100}; }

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

static std::vector<bool> pins(std::vector<int> raised) {
  std::vector<bool> t(9, false);
  for (int i : raised) t[i] = true;
  return t;
}

static Motion::Start start(Motion& m, FakeDriver& d, std::vector<int> raised) {
  bool t[9];
  const auto v = pins(raised);
  for (int i = 0; i < 9; i++) t[i] = v[i];
  return m.start(t, d.now);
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
    CHECK(d.log.size() == 9);  // every pin told to stop
  });

  test("one pin raises for the raise time, with its trim", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    m.hardwareReady();
    d.log.clear();
    CHECK(start(m, d, {4}) == Motion::Start::kStarted);
    CHECK(m.moving());
    CHECK(m.msUntilNextEvent(d.now, 5) == 350);
    Motion::Tick r;
    CHECK(run(m, d, &r) == 350 && r == Motion::Tick::kFinished);
    CHECK(d.log == (std::vector<std::string>{"0 go 5 1410", "350 stop 5"}));
    CHECK(m.raised(4) && !m.moving());
  });

  test("a raised pin lowers for the lower time it was raised with", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    m.hardwareReady();
    start(m, d, {8});
    run(m, d);
    m.setLowerMs(200);  // only for pins raised from now on
    d.log.clear();
    const uint32_t from = d.now;
    CHECK(start(m, d, {}) == Motion::Start::kStarted);
    CHECK(run(m, d) - from == 300);
    CHECK(d.log.back().find("stop 9") != std::string::npos);
    CHECK(d.log.front().find("go 9 1595") != std::string::npos);
    CHECK(!m.raised(8));
  });

  test("same pattern again: nothing moves", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    m.hardwareReady();
    start(m, d, {0, 1});
    run(m, d);
    d.log.clear();
    CHECK(start(m, d, {0, 1}) == Motion::Start::kDone);
    CHECK(d.log.empty());
  });

  test("full grid: column by column, two at a time, 100 ms between groups", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    m.hardwareReady();
    d.log.clear();
    start(m, d, {0, 1, 2, 3, 4, 5, 6, 7, 8});
    // 6 groups of 350 ms and 5 pauses of 100 ms.
    CHECK(run(m, d) == 6 * 350 + 5 * 100);
    CHECK(d.log[0] == "0 go 1 1400" && d.log[1] == "0 go 4 1400");
    CHECK(d.log[4] == "450 go 7 1400");  // the third pin of the left column moves alone
    CHECK(d.log[5] == "800 stop 7");
    CHECK(d.log[6] == "900 go 2 1400");
    for (int i = 0; i < 9; i++) CHECK(m.raised(i));
  });

  test("busy while moving", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    m.hardwareReady();
    start(m, d, {0});
    CHECK(start(m, d, {1}) == Motion::Start::kBusy);
    CHECK(!m.markAllLowered());
  });

  test("a failed pulse: the pins in its group are unknown until z", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    m.hardwareReady();
    d.failPulseAt = 1;  // the second pin of the first group
    CHECK(start(m, d, {0, 3}) == Motion::Start::kFault);
    CHECK(m.unknown(0) && m.unknown(3) && m.unknownCount() == 2);
    CHECK(!m.available() && !m.hardwareOk());
    CHECK(d.log.back().find("stop") != std::string::npos);  // the started servo is stopped
    CHECK(start(m, d, {}) == Motion::Start::kUnavailable);
    CHECK(m.hardwareReady() && !m.available());  // driver back, positions still unknown
    CHECK(m.markAllLowered() && m.available());
    CHECK(start(m, d, {0}) == Motion::Start::kStarted);
  });

  test("a failed stop mid-move: retried until it works", [] {
    FakeDriver d;
    Motion m(settings3x3(), d);
    m.hardwareReady();
    start(m, d, {0, 1});
    d.failStops = 2;  // the timed stop, and the retry in the fault handler
    Motion::Tick r;
    run(m, d, &r);
    CHECK(r == Motion::Tick::kFault && m.unknown(0));
    CHECK(m.retryStops());
    CHECK(d.log.back() == "350 stop 1");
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
    CHECK(d.log == (std::vector<std::string>{"0 go 1 1400", "350 stop 1"}));
  });

  test("timing survives the millisecond counter wrapping", [] {
    FakeDriver d;
    d.now = 0xFFFFFF00u;
    Motion m(settings3x3(), d);
    m.hardwareReady();
    start(m, d, {0});
    run(m, d);
    CHECK(d.now == 0xFFFFFF00u + 350);
  });

  printf(failures ? "\n%d check(s) failed\n" : "\nAll firmware motion tests passed\n", failures);
  return failures ? 1 : 0;
}
