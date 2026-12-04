FIRST: I am not a programmer! I am a copy-cat, do what I read and am told to do.
BUT what a world, with help from AI search and them spitting out code faster than you can read it—and most of the time it even compiles.

THIS is not a tutor of how to get EEZ Studio or ESP-IDF rolling, but any requests and questions I will gladly answer.

---

# CrowPanel Advance 7-inch ESP32-S3 LVGL Marlin HMI

Touchscreen controller for Marlin 3D printers using the Elecrow CrowPanel Advance 7-inch (ESP32-S3).

## Current Features

- Main, Print, Jog, and Settings screens
- Live temperatures, coordinates, and print progress
- Motion Settings (steps/mm, acceleration, feedrate, jerk, junction deviation)
- More Settings & Xtra Settings (retraction, PID, probe offset)
- Numeric keypad for editing values
- PID Autotune popup (Hotend & Bed) with running indicator and completion state
- Status log showing Marlin output with routine telemetry filtering
- Automatic loading of saved settings from Marlin (`M503`) and EEPROM save (`M500`)
- G-code Popup Pad to enter G-code commands
- Auto bed leveling and Z Stepper Auto-Align
- Filament manager
- Z babystepping tuning while printing
- Working toggles with NVS persistence, PID popup, numpad, and settings screens
- All Driver screens (`M906`, `M914`, `M913`, `M569`)
- Temperature beeps when target temperatures are reached
- Marlin Advanced Pause support (`Purge More` / `Continue` via `M876`)
- Dark-themed file browser with borders and consistent list refreshes
- Dark-mode `Power Off` (`M81`) and `Reboot` (`M997`) confirmation modals

## Hardware

- Elecrow CrowPanel Advance 7-inch (ESP32-S3, 8 MB PSRAM, GT911 touch, BM8563 RTC, STC8H1K28 I2C extender/buzzer)
- External buzzer option (e.g., SFM-27 wired to IO8 + GND)
- Marlin firmware (tested with `bugfix-2.1.x`)

## Build

ESP-IDF v5.5.4 + LVGL 8.4 + EEZ Studio

## License

Open source – feel free to fork and improve.

---

## Architecture, Temperature Sync & Build Notes

### Hardware & Firmware Architecture
- **Display & Touch:** CrowPanel Advance 7.0-inch (800×480 RGB LCD) powered by an ESP32-S3 (8 MB PSRAM) with GT911 capacitive touch and an STC8H1K28 I2C extender/buzzer/backlight controller.
- **Real-Time Clock:** Onboard BM8563 RTC accessed over I2C for date/time display and synchronization.
- **UI & Firmware Stack:** Built with **ESP-IDF v5.5.4**, **LVGL 8.4**, and **EEZ Studio** (`ui.h`, `screens.h`, `actions.c`), paired with UART1 Marlin communication (`main.cpp`) and an LVGL worker task (`lvgl_port_task` in `esp32_s3.c`).
- **Marlin Communication:** Sends G-code commands over UART1 (`send_gcode()`) and parses incoming telemetry lines (`T:` nozzle, `B:` bed, `C:` driver/chamber temps, `M27` SD byte progress, `M114` positions, and `//action:*` status/prompt lines).

### Nozzle & Bed Arc Sync Fix
Previously, incoming `T:` and `B:` telemetry lines in `main.cpp` set the LVGL arcs to the **current** measured temperature (`hcur` / `bcur`) and unconditionally overwrote target temperature labels with Marlin's previous target (`hset` / `bset`), causing the arc knob to snap back right after release.

- **Sync Holdoff Guards (`hmi_ui_sync.h` & `actions.c`):** Track active touch (`LV_EVENT_PRESSED` / `LV_EVENT_PRESSING`) and a ~1500 ms post-release holdoff (`LV_EVENT_RELEASED`) using FreeRTOS ticks before sending `M104` (nozzle) or `M140` (bed) via `send_gcode()`. Expose `ui_should_ignore_nozzle_sync()` and `ui_should_ignore_bed_sync()` to C++.
- **Target vs. Current Telemetry (`main.cpp`):** Update current temperature labels from `hcur` / `bcur`, and only sync arc values and target labels from `hset` / `bset` when `!ui_should_ignore_*_sync()`.
- **C / C++ Linkage:** Include C headers from `main.cpp` inside an `extern "C"` block so C++ symbol name mangling does not cause `undefined reference` linker errors:

```cpp
extern "C" {
#include "hmi_ui_sync.h"
}
