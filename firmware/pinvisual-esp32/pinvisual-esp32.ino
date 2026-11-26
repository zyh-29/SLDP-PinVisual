// PinVisual 3 x 3 continuous-rotation servo board.
//
// loop() never waits for a servo: motion.cpp times each move, and the board acknowledges a command when its move
// ends. Bluetooth, the serial monitor and stop retries keep running while the pins move.
#include <BLE2902.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <atomic>
#include <freertos/queue.h>
#include <stdlib.h>

#include "config.h"
#include "motion.h"
#include "protocol.h"

#if PV_SERVO_BOARDS
#include <Adafruit_PWMServoDriver.h>
#include <Wire.h>
#endif

namespace {

using pinvisual::Motion;
using pinvisual::OutputResult;

constexpr size_t kPinCount = PV_ROWS * PV_COLS;
constexpr size_t kFirstPin = PV_SERVO_BOARDS ? 0 : PV_TEST_PIN;
constexpr size_t kPinLimit = PV_SERVO_BOARDS ? kPinCount : PV_TEST_PIN + 1;
constexpr size_t kBatchSize = 2;
constexpr uint32_t kBatchPauseMs = 100;
// Worst case: every pin changes, so each column moves in groups of kBatchSize.
constexpr size_t kMaxBatches = PV_SERVO_BOARDS ? PV_COLS * ((PV_ROWS + kBatchSize - 1) / kBatchSize) : 1;
constexpr uint32_t kMaxTurnMs = (PV_MOVE_BUDGET_MS - (kMaxBatches - 1) * kBatchPauseMs) / kMaxBatches;
constexpr uint32_t kMinTurnMs = 20;
// How often to retry a failed stop, and to look for a servo driver that stopped answering.
constexpr uint32_t kStopRetryMs = 100;
constexpr uint32_t kRecoverEveryMs = 2000;
// Wait after a disconnect before advertising again.
constexpr uint32_t kReadvertiseMs = 100;
constexpr uint32_t kIdleLoopMs = 5;

constexpr int16_t kTrimUs[] = PV_TRIM_US;

constexpr bool trimsValid() {
  for (int16_t trim : kTrimUs) {
    if (PV_UP_US + trim < 1000 || PV_UP_US + trim > 2000 || PV_DOWN_US + trim < 1000 || PV_DOWN_US + trim > 2000) {
      return false;
    }
  }
  return true;
}

static_assert(PV_TEST_PIN >= 0 && PV_TEST_PIN < PV_ROWS * PV_COLS, "Invalid test pin");
static_assert(!PV_SERVO_BOARDS || kPinCount <= PV_CHANNELS_PER_BOARD, "Grid exceeds one PCA9685");
static_assert(kPinCount <= pinvisual::kMaxPins, "Grid exceeds the motion planner");
static_assert(sizeof(kTrimUs) / sizeof(kTrimUs[0]) == kPinCount, "PV_TRIM_US needs one value per pin");
static_assert(trimsValid(), "PV_UP_US, PV_DOWN_US plus PV_TRIM_US must stay within 1000-2000 us");
static_assert(PV_SERVO_TURN_MS >= kMinTurnMs && PV_SERVO_TURN_MS <= kMaxTurnMs,
              "PV_SERVO_TURN_MS does not fit PV_MOVE_BUDGET_MS");
static_assert(PV_SERVO_LOWER_MS >= kMinTurnMs && PV_SERVO_LOWER_MS <= kMaxTurnMs,
              "PV_SERVO_LOWER_MS does not fit PV_MOVE_BUDGET_MS");

// Sends pulses through the PCA9685, or straight from GPIO18 when PV_SERVO_BOARDS is 0.
class Driver : public pinvisual::ServoDriver {
 public:
  // Starts (or restarts) the hardware. Safe to call again after a failure.
  bool begin() {
#if PV_SERVO_BOARDS
    if (wireStarted_) Wire.end();
    wireStarted_ = Wire.begin(PV_I2C_SDA, PV_I2C_SCL);
    if (!wireStarted_ || !pca_.begin()) return false;
    pca_.setOscillatorFrequency(PV_OSCILLATOR_HZ);
    pca_.setPWMFreq(PV_SERVO_HZ);
    return true;
#else
    if (!attached_) attached_ = ledcAttach(PV_DIRECT_GPIO, PV_SERVO_HZ, kLedcBits);
    return attached_;
#endif
  }

  bool pulse(size_t pin, uint16_t us) override {
#if PV_SERVO_BOARDS
    // The PCA9685 divides each frame into 4096 ticks.
    const uint32_t ticks = (uint32_t{us} * PV_SERVO_HZ * 4096 + 500000) / 1000000;
    return pca_.setPWM(pin, 0, ticks) == 0;
#else
    // 64-bit math: us * 50 * 65536 does not fit in 32 bits.
    const uint64_t duty = uint64_t{us} * PV_SERVO_HZ * (1u << kLedcBits) / 1000000;
    return pin == PV_TEST_PIN && ledcWrite(PV_DIRECT_GPIO, static_cast<uint32_t>(duty > kLedcMax ? kLedcMax : duty));
#endif
  }

  bool stop(size_t pin) override {
#if PV_SERVO_BOARDS
    return pca_.setPWM(pin, 0, 4096) == 0;  // Full off: no pulses.
#else
    return pin == PV_TEST_PIN && ledcWrite(PV_DIRECT_GPIO, 0);
#endif
  }

 private:
#if PV_SERVO_BOARDS
  Adafruit_PWMServoDriver pca_{PV_FIRST_I2C_ADDRESS};
  bool wireStarted_ = false;
#else
  static constexpr uint8_t kLedcBits = 16;
  static constexpr uint32_t kLedcMax = (1u << kLedcBits) - 1;
  bool attached_ = false;
#endif
};

const pinvisual::MotionSettings kMotionSettings = {
    PV_ROWS, PV_COLS, kFirstPin, kPinLimit, PV_UP_US, PV_DOWN_US, kTrimUs,
    PV_SERVO_TURN_MS, PV_SERVO_LOWER_MS, kBatchSize, kBatchPauseMs,
};

Driver driver;
Motion motion(kMotionSettings, driver);

void printUnknownPins() {
  for (size_t pin = kFirstPin; pin < kPinLimit; ++pin) {
    if (motion.unknown(pin)) Serial.printf(" %u", static_cast<unsigned>(pin + 1));
  }
}

// Connects the protocol to the motion planner.
class Grid : public pinvisual::PinOutput {
 public:
  OutputResult show(const uint8_t* bitmap, uint8_t, uint8_t) override {
    bool target[kPinCount]{};
    for (size_t pin = kFirstPin; pin < kPinLimit; ++pin) target[pin] = pinvisual::pinRaised(bitmap, pin);
    return startMove(target);
  }

  OutputResult lowerAll() override {
    const bool target[kPinCount]{};
    return startMove(target);
  }

 private:
  static OutputResult startMove(const bool* target) {
    switch (motion.start(target, millis())) {
      case Motion::Start::kDone:
        return OutputResult::kDone;
      case Motion::Start::kStarted:
        return OutputResult::kStarted;
      case Motion::Start::kBusy:
        return OutputResult::kBusy;
      case Motion::Start::kUnavailable:
        Serial.println("Pattern refused: servo output unavailable (send s for details)");
        return OutputResult::kFault;
      case Motion::Start::kFault:
        Serial.print("Servo output write failed. Check wiring. Lower pins");
        printUnknownPins();
        Serial.println(" by hand, then send z.");
        break;
    }
    return OutputResult::kFault;
  }
};

struct CommandWrite {
  size_t length;
  uint8_t bytes[PV_MTU - 3];
};

Grid grid;
pinvisual::Board board(PV_ROWS, PV_COLS, grid);
QueueHandle_t writes;
BLECharacteristic* ackChar;
std::atomic<bool> connected{false};
std::atomic<bool> disconnected{false};

bool serialMove = false;
uint32_t lastStopRetry = 0;
uint32_t lastRecover = 0;
bool readvertisePending = false;
uint32_t disconnectedAt = 0;

class Cmd : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    CommandWrite write{};
    write.length = c->getLength();
    if (write.length == 0 || write.length > sizeof(write.bytes)) return;
    memcpy(write.bytes, c->getData(), write.length);
    xQueueSend(writes, &write, 0);  // If full, the app retries after its ACK timeout.
  }
};

class Srv : public BLEServerCallbacks {
  void onConnect(BLEServer*) override {
    connected = true;
    Serial.println("App connected");
  }
  void onDisconnect(BLEServer*) override {
    connected = false;
    disconnected = true;
  }
};

void sendAck(uint8_t (&ack)[pinvisual::kAckSize]) {
  if (!ackChar || !connected) return;
  ackChar->setValue(ack, sizeof(ack));
  ackChar->notify();
}

void startServos() {
  if (!driver.begin()) {
#if PV_SERVO_BOARDS
    Serial.printf("PCA9685 0x%02X not detected (SDA GPIO%d, SCL GPIO%d). Retrying every %lu s.\n",
                  PV_FIRST_I2C_ADDRESS, PV_I2C_SDA, PV_I2C_SCL, static_cast<unsigned long>(kRecoverEveryMs / 1000));
#else
    Serial.printf("Servo output on GPIO%d failed to start. Retrying every %lu s.\n", PV_DIRECT_GPIO,
                  static_cast<unsigned long>(kRecoverEveryMs / 1000));
#endif
    return;
  }
  if (!motion.hardwareReady()) {
    Serial.println("Servo output did not accept the stop signal. Retrying.");
    return;
  }
#if PV_SERVO_BOARDS
  Serial.printf("PCA9685 0x%02X detected, servo channels 0-%u\n", PV_FIRST_I2C_ADDRESS,
                static_cast<unsigned>(kPinCount - 1));
#else
  Serial.printf("Servo signal on GPIO%d\n", PV_DIRECT_GPIO);
#endif
}

// Retries failed stops and restarts a servo driver that stopped answering. Only between moves.
void maintainServos(uint32_t now) {
  if (motion.moving()) return;
  if (now - lastStopRetry >= kStopRetryMs) {
    lastStopRetry = now;
    motion.retryStops();
  }
  if (motion.hardwareOk() || now - lastRecover < kRecoverEveryMs) return;
  lastRecover = now;
  if (!driver.begin() || !motion.hardwareReady()) return;
  if (motion.unknownCount() == 0) {
    Serial.println("Servo output ready");
  } else {
    Serial.print("Servo driver answering again. Lower pins");
    printUnknownPins();
    Serial.println(" by hand, then send z.");
  }
}

void onMoveEnded(Motion::Tick result) {
  const bool ok = result == Motion::Tick::kFinished;
  if (!ok) {
    Serial.print("Servo output write failed. Check wiring. Lower pins");
    printUnknownPins();
    Serial.println(" by hand, then send z.");
  } else if (serialMove) {
    Serial.println("Done");
  }
  serialMove = false;
  uint8_t ack[pinvisual::kAckSize];
  if (board.finish(ok, ack)) sendAck(ack);
}

// ---- Serial monitor ----

void printStatus() {
  Serial.printf("Servo output %s. Raise %lu ms, lower %lu ms (limit %lu ms).\n",
                motion.available() ? "ready" : (motion.hardwareOk() ? "waiting for z" : "unavailable"),
                static_cast<unsigned long>(motion.raiseMs()), static_cast<unsigned long>(motion.lowerMs()),
                static_cast<unsigned long>(kMaxTurnMs));
  for (size_t pin = kFirstPin; pin < kPinLimit; ++pin) {
    const char* state = motion.unknown(pin) ? "UNKNOWN" : (motion.raised(pin) ? "UP" : "DOWN");
    Serial.printf("  %u: %-7s up %d us, down %d us\n", static_cast<unsigned>(pin + 1), state, PV_UP_US + kTrimUs[pin],
                  PV_DOWN_US + kTrimUs[pin]);
  }
}

// Reads a whole number after the command letter. False when the text is not a number.
bool parseNumber(const char* text, long& out) {
  char* end;
  out = strtol(text, &end, 10);
  return end != text && *end == '\0';
}

void moveOnePin(bool up, const char* arg) {
  long number = PV_TEST_PIN + 1;
  if (*arg && !parseNumber(arg, number)) number = 0;
  if (number <= static_cast<long>(kFirstPin) || number > static_cast<long>(kPinLimit)) {
    Serial.printf("Enter a pin number from %u to %u\n", static_cast<unsigned>(kFirstPin + 1),
                  static_cast<unsigned>(kPinLimit));
    return;
  }
  bool target[kPinCount]{};
  for (size_t pin = kFirstPin; pin < kPinLimit; ++pin) target[pin] = motion.raised(pin);
  target[number - 1] = up;
  switch (motion.start(target, millis())) {
    case Motion::Start::kDone:
      Serial.printf("Pin %ld is already %s\n", number, up ? "up" : "down");
      break;
    case Motion::Start::kStarted:
      serialMove = true;
      break;
    case Motion::Start::kBusy:
      Serial.println("Pins are moving. Try again when they stop.");
      break;
    case Motion::Start::kUnavailable:
      Serial.println("Servo output unavailable (send s for details)");
      break;
    case Motion::Start::kFault:
      onMoveEnded(Motion::Tick::kFault);
      break;
  }
}

void setTurnTime(bool raise, const char* arg) {
  long ms;
  if (!parseNumber(arg, ms) || ms < static_cast<long>(kMinTurnMs) || ms > static_cast<long>(kMaxTurnMs)) {
    Serial.printf("Use %c%lu through %c%lu to set the %s time in ms\n", raise ? 't' : 'l',
                  static_cast<unsigned long>(kMinTurnMs), raise ? 't' : 'l', static_cast<unsigned long>(kMaxTurnMs),
                  raise ? "raise" : "lower");
    return;
  }
  if (raise) {
    motion.setRaiseMs(ms);
    Serial.printf("Raise time %ld ms\n", ms);
  } else {
    motion.setLowerMs(ms);
    Serial.printf("Lower time %ld ms for pins raised from now on\n", ms);
  }
}

void serialCommand(const char* line) {
  const char* arg = line + 1;
  switch (line[0]) {
    case 's':
      printStatus();
      break;
    case 'u':
    case 'd':
      moveOnePin(line[0] == 'u', arg);
      break;
    case 't':
    case 'l':
      setTurnTime(line[0] == 't', arg);
      break;
    case 'z':
      if (motion.markAllLowered()) {
        Serial.println(motion.available() ? "All pins marked lowered" : "All pins marked lowered (servo output unavailable)");
      } else {
        Serial.println("Pins are moving. Try again when they stop.");
      }
      break;
    default:
      Serial.println("Commands: s, u<n>, d<n>, t<ms>, l<ms>, z");
      break;
  }
}

// Collects a line without waiting for it, so the servos stay on time.
void readSerial() {
  static char line[24];
  static size_t length = 0;
  while (Serial.available()) {
    const int c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (length == 0) continue;
      line[length] = '\0';
      length = 0;
      serialCommand(line);
    } else if (length < sizeof(line) - 1) {
      line[length++] = static_cast<char>(c);
    }
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(500);
  startServos();
  Serial.println(
      "Serial Monitor: s = status, u/d = test pin up/down, u<n>/d<n> = pin n, t<ms> = raise time, l<ms> = lower time, "
      "z = mark all pins lowered (after lowering them by hand)");

  writes = xQueueCreate(4, sizeof(CommandWrite));
  if (!writes) {
    Serial.println("Could not initialize the Bluetooth command queue");
    return;
  }

  BLEDevice::init(PV_DEVICE_NAME);
  BLEDevice::setMTU(PV_MTU);
  BLEServer* server = BLEDevice::createServer();
  server->setCallbacks(new Srv());
  BLEService* service = server->createService(PV_SERVICE_UUID);
  service->createCharacteristic(PV_COMMAND_UUID, BLECharacteristic::PROPERTY_WRITE)->setCallbacks(new Cmd());
  ackChar = service->createCharacteristic(PV_ACK_UUID, BLECharacteristic::PROPERTY_NOTIFY);
  ackChar->addDescriptor(new BLE2902());
  service->start();

  BLEAdvertisementData adv, scan;
  adv.setFlags(0x06);
  adv.setCompleteServices(BLEUUID(PV_SERVICE_UUID));
  scan.setName(PV_DEVICE_NAME);
  BLEDevice::getAdvertising()->setAdvertisementData(adv);
  BLEDevice::getAdvertising()->setScanResponseData(scan);
  BLEDevice::startAdvertising();
  Serial.println("Advertising as " PV_DEVICE_NAME);
}

void loop() {
  uint32_t now = millis();

  const Motion::Tick tick = motion.tick(now);
  if (tick == Motion::Tick::kFinished || tick == Motion::Tick::kFault) onMoveEnded(tick);

  if (disconnected.exchange(false)) {
    if (writes) xQueueReset(writes);
    board.resetSession();  // A move in progress finishes, but is no longer acknowledged.
    readvertisePending = true;
    disconnectedAt = now;
    Serial.println("App disconnected");
  }
  if (readvertisePending && now - disconnectedAt >= kReadvertiseMs) {
    readvertisePending = false;
    BLEDevice::startAdvertising();
  }

  CommandWrite write;
  uint8_t ack[pinvisual::kAckSize];
  while (writes && xQueueReceive(writes, &write, 0) == pdTRUE) {
    if (board.receive(write.bytes, write.length, millis(), ack)) sendAck(ack);
  }

  maintainServos(now);
  readSerial();

  now = millis();
  const uint32_t wait = motion.msUntilNextEvent(now, kIdleLoopMs);
  delay(wait < kIdleLoopMs ? wait : kIdleLoopMs);
}
