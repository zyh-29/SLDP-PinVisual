# PinVisual ESP32 firmware

The Arduino sketch receives 3 × 3 patterns over Bluetooth LE as `PinVisual-01`.
It drives nine 180° (positional) servos: each servo gets the pulse for its angle
long enough to get there (350 ms), then the pulse stops so the servo is quiet;
its gearbox keeps the light pin in place. Every pin has its own **level** pulse, where its horn is horizontal and
points at its pin, so the link stays close to straight. A raised pin sits at
level plus the up swing (360 µs, about 32°) and a lowered pin at level minus the
down swing (250 µs, about 22°). The calibration is done from the Serial Monitor
and saved on the board.

Each pattern or reset moves changed pins one column at a time, from left to
right. Up to two servos in the same column move together, with a 100 ms pause
between groups. The board acknowledges the command once the servos have had
time to arrive. The sketch never waits inside `loop()`, so Bluetooth and the
Serial Monitor keep working while pins move; a second command that arrives
mid-move is answered Busy and the app retries it. At power-up the board lowers
every pin.

## Wire and test the 3 × 3 board

Use one PCA9685 board at its default I²C address (`0x40`, all address jumpers
open). Connect the servos to channels **0–8** as viewed from the front of the
board.

| Pin row | Left channel | Center channel | Right channel |
|---|---:|---:|---:|
| Top | 0 | 1 | 2 |
| Middle | 3 | 4 | 5 |
| Bottom | 6 | 7 | 8 |

On an original ESP32 DevKit, wire the connections below. Other ESP32 boards may
need different `PV_I2C_SDA` and `PV_I2C_SCL` values in `config.h`.

| Connect | To |
|---|---|
| ESP32 D32 (GPIO32) | PCA9685 SDA |
| ESP32 D22 (GPIO22) | PCA9685 SCL |
| ESP32 3V3 | PCA9685 VCC (logic power) |
| Buck converter output + | PCA9685 V+ (at the servo's rated voltage) |
| Buck converter output − and ESP32 GND | PCA9685 GND |
| Each servo's signal, power, and ground | Its channel's PWM, V+, and GND, respectively |

Keep OE low so the driver outputs are enabled. VCC powers the controller and
V+ powers the servo. Check V+ to GND at the driver board if the controller is
detected but the servo does not move.

1. In Arduino IDE, install the **esp32** board package by Espressif and the
   **Adafruit PWM Servo Driver Library** with its **Adafruit BusIO** dependency.
2. Open `pinvisual-esp32/pinvisual-esp32.ino`, select your ESP32 and serial port,
   and upload. Open Serial Monitor at **115200 baud** with **New Line** enabled.
3. Reset the ESP32. Look for `PCA9685 0x40 detected, servo channels 0-8`. If it
   says `not detected`, check SDA, SCL, 3.3 V at VCC, shared GND, and the address pads.
4. Send `u1` and `d1` to raise and lower the top-left pin, then repeat for pins
   2 through 9. Serial pin numbers start at 1, so `u9` raises the bottom-right pin
   on channel 8. Bare `u` and `d` default to pin 1.
5. Calibrate each pin once (the values are saved on the board):
   - Send `c1` to select pin 1. Its servo moves to its current level pulse.
   - Send `+` or `-` (10 µs steps, or `+50` / `-50`) until the horn is
     **horizontal, pointing at its pin**, then send `v` to store that as level.
     If the horn needs a pulse below about 750 µs or above about 2250 µs, it sits
     too far round on the spline: pull it off, push it back on one tooth closer
     to level, and try again.
   - Send `u1` and `d1`. If the pin moves the wrong way, send `f` (flip).
     The defaults already flip pins 3, 6 and 9, because the v4 right rack mounts
     that column's servos mirrored.
   - Repeat for pins 2–9, then send `w` to save. `w` also prints the values as
     `PV_LEVEL_US` and `PV_UP_DIR` lines you can paste into `config.h`.
   - `a<us>` and `b<us>` change how far up and down swing from level (for
     example `a400` lifts the pins higher). Above about 420 µs the pin's fork
     can reach the guide plate. Send `w` to keep the change.
   - `s` shows every pin's state, level, direction and pulses. `t<ms>` and
     `l<ms>` set how long each servo gets its pulse for a raise and a lower
     (350 ms by default) until restart; save them as `PV_SERVO_TURN_MS` and `PV_SERVO_LOWER_MS`.
   - `z` lowers every pin.
6. Connect to `PinVisual-01` in the app. In **Display**, select multiple pins
   and tap **Send Pattern**, then use **Reset Physical Pins** to lower them.
   **Pin Test** exercises the top-left pin. See [the BLE protocol](../docs/PROTOCOL.md)
   for message details.

The firmware can detect an I²C write failure and report a hardware fault to the
app. It has no sensor that verifies the servo has power or the pin has moved.
After a failure it stops the pulses to the servos that were moving (they go
limp), and looks for the driver again every 2 s, so a loose wire can be fixed
without a restart. When the driver answers again the board lowers every pin.
Pins shown as `UNKNOWN` by `s` are driven again by the next move.

To test a direct signal connection instead, set `PV_SERVO_BOARDS` to `0` in
`config.h` and `PIN_TEST.usesPca9685` to `false` in `src/config/hardware.ts`. Connect
the servo signal to GPIO18 and use a separate servo supply with shared ground.

Run `npm run test:firmware` for the host-side protocol and motion timing tests
(`firmware/test/`). CI runs them on every push.
