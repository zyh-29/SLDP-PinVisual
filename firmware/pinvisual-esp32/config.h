// PinVisual board settings. Change these to match your build.
//
// The grid size and the Bluetooth IDs must match the app (src/config/hardware.ts).
// The app's tests check that they do (src/config/__tests__/firmwareConfig.test.ts).
#pragma once

#include <stdint.h>

// ---- Grid (must match GRID in src/config/hardware.ts) ----
// Six servos: the bottom two rows of the 3 x 3 board, the only ones fitted. The 5 x 6 board needs support for
// multiple drivers.
#define PV_ROWS 2
#define PV_COLS 3

// ---- Bluetooth (must match BLE in src/config/hardware.ts) ----
// The app lists devices whose name starts with "PinVisual" first.
#define PV_DEVICE_NAME "PinVisual-01"
#define PV_SERVICE_UUID "7a1e0001-3c4b-4f2a-9b8e-5d6c7b8a9f01"
#define PV_COMMAND_UUID "7a1e0002-3c4b-4f2a-9b8e-5d6c7b8a9f01"
#define PV_ACK_UUID "7a1e0003-3c4b-4f2a-9b8e-5d6c7b8a9f01"
// Largest MTU accepted (the app asks for 185 on Android; iOS picks its own).
#define PV_MTU 185

// ---- Servo boards (PCA9685) ----
// The PCA9685 at 0x40 drives pins in row order on channels 3 through 8 (0 through 2 were the top row, not fitted).
// PV_FIRST_CHANNEL is the first pin's channel (must match SERVO_LAYOUT.firstChannel in the app).
#define PV_FIRST_CHANNEL 3
#define PV_FIRST_I2C_ADDRESS 0x40
#define PV_CHANNELS_PER_BOARD 16
// Use D32 for SDA and D22 for SCL on this prototype.
#define PV_I2C_SDA 32
#define PV_I2C_SCL 22
// Hobby servos expect a pulse every 20 ms (50 Hz).
#define PV_SERVO_HZ 50
// Nominal PCA9685 oscillator frequency. Adjust if measured pulses differ from the requested widths.
#define PV_OSCILLATOR_HZ 25000000

// ---- 180-degree (positional) servos ----
// Serial u/d defaults to this grid pin (0 = top-left). Direct GPIO mode also uses it.
#define PV_TEST_PIN 0
#define PV_DIRECT_GPIO 18
// 1 = drive the full grid on the PCA9685. 0 = drive the test pin through GPIO18.
#define PV_SERVO_BOARDS 1

// Rack-and-pinion build: a 14-tooth gear (pitch radius 7 mm) on each servo drives a toothed pin, so the pin moves
// about 0.12 mm per degree. Each pin has a LEVEL pulse = the middle of its travel (cap about 5.5 mm above the lid);
// up = level + up swing, down = level - down swing. Each servo's level differs a little (the pin meshes one tooth at a
// time). Find it with the serial c, +, -, v commands and save with w; values saved on the board override these.
#define PV_LEVEL_US {1500, 1500, 1500, 1500, 1500, 1500}
// Per pin: 1 if a longer pulse raises the pin, -1 if a shorter one does (serial f flips it).
// The right rack mounts the right-column servos mirrored (shafts facing the other way), so pins 3 and 6
// turn the opposite way for "up".
#define PV_UP_DIR {-1, -1, 1, -1, -1, 1}
// How far up and down swing from level, in us (about 11 us per degree, 0.12 mm of pin travel per degree).
// 415 us each way is about 37 degrees, about 4.6 mm: 9.1 mm total, from 1 mm to 10 mm above the lid. A bigger
// swing pushes the cap into the bottom of its recess (servo strains) or lifts the pin higher; the toothed part of the
// pin covers about 2 mm extra each way. Serial a<us> and b<us> change them.
#define PV_UP_SWING_US 415
#define PV_DOWN_SWING_US 415
// Every pulse is clamped to this range (the servo's rated travel).
#define PV_PULSE_MIN_US 500
#define PV_PULSE_MAX_US 2500
// 0 = stop the pulses once a servo has had time to arrive: it goes quiet and draws no holding current, and the
// gearbox keeps the light pin in place. 1 = keep sending the pulse so each servo actively holds its pin (it hums).
#define PV_HOLD_PINS 0

// How long each servo gets the pulse before it is released: enough to finish the swing (about 0.1 s per 60 degrees)
// with margin, even for the first move after power-up from an unknown angle. 800 ms is the most PV_MOVE_BUDGET_MS
// allows for a full-grid change. Serial t<ms> and l<ms> try values until restart.
#define PV_SERVO_TURN_MS 350
#define PV_SERVO_LOWER_MS 350

// The board acknowledges a pattern once every servo has reached its position. The slowest full-grid change must
// finish within this many milliseconds, which stays under the app's 3 s ACK timeout (PROTOCOL.ackTimeoutMs) with room for the
// Bluetooth round trip. The sketch refuses turn times that would exceed it.
#define PV_MOVE_BUDGET_MS 2600
