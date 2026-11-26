# PinVisual ESP32 firmware

The Arduino sketch receives 3 × 3 patterns over Bluetooth LE as `PinVisual-01`.
It drives nine continuous-rotation servos. Each pattern or reset moves changed
pins one column at a time, from left to right. Up to two servos in the same
column move together, with a 100 ms pause between groups. The board
acknowledges the command after all the pulses stop. The sketch never waits
inside `loop()`, so Bluetooth and the Serial Monitor keep working while pins
move; a second command that arrives mid-move is answered Busy and the app
retries it. Start with all pins physically lowered when powering on or
resetting the ESP32.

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
5. Send `s` to see the output status, assumed positions, pulse widths, and
   raise and lower times (350 ms each by default). Calibrate in this order:
   - **Direction.** If a pin moves the wrong way, swap `PV_UP_US` and
     `PV_DOWN_US` in `config.h`.
   - **Neutral trim.** A servo whose neutral is not exactly 1500 µs spins
     faster one way than the other, so its pin drifts over many moves. Find
     the width where it stands still and enter the difference from 1500 in
     that pin's slot of `PV_TRIM_US`.
   - **Times.** `t325` sets a 325 ms raise and `l300` a 300 ms lower, until
     restart. A pin that creeps upward over repeated moves needs a longer
     lower time; one that creeps downward needs a shorter one. A raised pin
     lowers for the time that applied when it went up. The full-grid mode
     accepts 20–350 ms, the most that fits `PV_MOVE_BUDGET_MS` (the slowest
     full-grid change must finish inside the app's 3 s acknowledgement
     timeout). Save the values as `PV_SERVO_TURN_MS` and `PV_SERVO_LOWER_MS`.
   - **Re-zero.** The board can't sense pin positions. If the pins drifted,
     or the ESP32 lost power with pins up, lower them by hand and send `z`
     to mark every pin as lowered.
6. Connect to `PinVisual-01` in the app. In **Display**, select multiple pins
   and tap **Send Pattern**, then use **Reset Physical Pins** to lower them.
   **Pin Test** exercises the top-left pin. See [the BLE protocol](../docs/PROTOCOL.md)
   for message details.

The firmware can detect an I²C write failure and report a hardware fault to the
app. It has no sensor that verifies the servo has power or the pin has moved.
After a failure it retries stopping the servos every 100 ms and looks for the
driver again every 2 s, so a loose wire can be fixed without a restart. Pins
that were mid-move when it failed are shown as `UNKNOWN` by `s`. Lower them by
hand and send `z` before sending more patterns.

To test a direct signal connection instead, set `PV_SERVO_BOARDS` to `0` in
`config.h` and `PIN_TEST.usesPca9685` to `false` in `src/config/hardware.ts`. Connect
the servo signal to GPIO18 and use a separate servo supply with shared ground.

Run `npm run test:firmware` for the host-side protocol and motion timing tests
(`firmware/test/`). CI runs them on every push.
