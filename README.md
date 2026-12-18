FIRST: I am not a programmer! I am a sorta copy-cat, Copy & and Paste and try etc..
BUT what a worlds, diffrence with the help from AI search and them spitting out code faster than you can read it.and most of the time it even compiles.

THIS is not a tutor of how to get EEZ Studio or ESP-IDF rolling, but any requests and questions I will gladly answer.

## Demo Video
<img width="1184" height="664" alt="image" src="https://github.com/user-attachments/assets/f8cb02b6-7727-465d-8b3f-aa3f44256d59" />  
## Demo Video

[![CrowPanel Demo](https://img.youtube.com/vi/YOUR_VIDEO_ID/0.jpg)]([https://www.youtube.com/watch?v=C4EraV1g3FE](https://youtu.be/C4EraV1g3FE))




---  Only few controllers have the bells and whistlse for so many settings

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
- Dark-mode `Stop` (`"M524"`)(`"M104 S0"`)(`"M140 S0"`)(`"G91"`)(`"G1 Z10 F600"`)(`"G90"`)(`"G28 X"`) with confirmation modals
- Sort Button for file browser

## Hardware

- Elecrow CrowPanel Advance 7-inch (ESP32-S3, 8 MB PSRAM, GT911 touch, BM8563 RTC, STC8H1K28 I2C extender/buzzer)
- External buzzer option (e.g., SFM-27 wired to IO8 + GND)
- Marlin firmware (tested with `bugfix-2.1.x`)
- BTT Octopus 1.1
- TMC5160 Drivers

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


*******************************************************************************************************************

12-17-2026
- **Progress**
- grok fixes for placeholder update 

"TMC driver screens: live M906/M569 parsing + Refresh button

- Parser handles both M503 style and direct 'driver current:' / 'driver mode:' reports
- Refresh button on driver screens sends M906 + M569
- Removed M500 from Z-auto Align
- removed Z auto align and ABL buttons from driver screen, replace with Big Jog Screen Button

  <img width="746" height="453" alt="image" src="https://github.com/user-attachments/assets/91eced49-b5be-401d-9a0d-ba534166a293" />


https://grok.com/share/bGVnYWN5LWNvcHk_91eb398f-be21-4b33-bb35-98ffd381f54b

*******************************************************************************************************************

12-7-2026
- **Progress**
- Added [HEALTH] readings py Scripts in root folder  

<img width="1354" height="647" alt="image" src="https://github.com/user-attachments/assets/704f3967-b7cc-45b0-8af2-d6c70aedd6f4" />

What This Log Shows
Zero resets and steady memory/stack: No reboots, psram stayed locked at 4960700B, cur_stack_hwm stayed flat at 812B, and heap_int stayed comfortably in the 85.9 KB–90.3 KB range (85919B to 90323B) with zero leak trend.

Zero queue drops: cmd_q=0, log_q=0, gcode_drop=0, and log_drop=0 across the entire capture.

Heating is active, and ok timeouts are frequent during busy periods: By 15:05:52, the hotend and bed were holding T:245.13 /245.00 B:69.99 /70.00 (with chamber C:23.52 and heater PWMs @:92 B@:22), and there were 20 W (...) MARLIN_HMI: LVGL lock timeout lines in this window.

Most dropped lines are just ok, with one telemetry line at the end: Almost all of those warnings dropped plain ok lines, and one at 15:05:52 dropped ok T:245.13 /245.00 B:69.99 /70.00 C:23.52 /0.00 @:92 B@:22—harmless for a single periodic temperature reading since M155 S2 keeps sending updates every couple of seconds, and the print kept running without any hiccups.
Your baseline is solid for a long print: Zero crashes, zero queue drops, and rock-steady heap/PSRAM/stack numbers over a real heated print are strong signs that your current firmware is safe

********************************************************************************************************************
12-6-2026


## Recent Updates — Active Print Safety Lock, Stop Confirmation & Pause / Filament Change Handling

### Active Print File-Browser Lock
* **Visual & Input Lock (`ui_set_file_browser_locked`):** Dims (`LV_OPA_40`), disables (`LV_STATE_DISABLED`), and blocks clicks on `objects.file_browser_list` via `lv_async_call` while a print is active, restoring full opacity (`LV_OPA_COVER`) and interactivity once the print finishes or stops.
* **Action & Confirmation Guards:** Blocks file-browser and media commands (`M20`, `M21`, `M22`, `M34`, USB mount/refresh, and folder navigation) as well as print-confirmation prompts (`show_print_confirmation` / `confirm_print_cb`) whenever `ui_is_print_active()` is true.

### Stop Print Confirmation & State Synchronization
* **Confirmation Dialog (`stop_print_confirm_cb`):** Adds a dark-themed (`#181C24`) `"Cancel Print Job?"` confirmation dialog on the Print screen so accidental taps on **Stop** can be canceled safely.
* **Safe Abort Sequence (`action_stop_button_print_screen`):** When **Yes** is confirmed, immediately resets print state via `ui_notify_print_stopped()`, sends `M524` to cancel the SD/USB job, turns off hotend (`M104 S0`), bed (`M140 S0`), and part fan (`M106 S0`), performs a safe relative Z lift (`G91` / `G1 Z10 F600` / `G90`), and parks/homes X (`G28 X`).
* **Marlin Parser State Reset (`finish_or_abort_print_state`):** Synchronizes `isPrinting`, `s_printing`, print byte counters, pause/filament popups, and the file browser lock across normal completion (`Done printing file`, `Print job completed`), cancel/abort (`//action:cancel`, `//action:abort`), and Marlin stop responses (`File deleted:PLR`, `3D Printer Ready.`).

### Pause / Resume & Filament Runout / Change (`M600`) Popups
* **Unified Marlin Prompt Parsing (`parse_marlin_line`):** Cleanly separates `//action:prompt_begin ` handling (`FilamentRunout`, `Nozzle Parked`, and `Paused`) from completion/abort checks and resume notifications (`//action:resumed`, `//action:resume`, `//action:prompt_begin Resuming`), preventing overlapping popups or missed state resets.
* **Pause & Resume Handshake (`marlin_set_pausing_in_progress` / `marlin_consume_resume_pending`):** Disables the Pause button while Marlin parks the nozzle (`M25`), displays the **Paused** modal once parked (`Nozzle Parked` / `echo:busy: paused for user`), and coordinates `M108` + `M876 S1` when resuming so the HMI and Marlin host-prompt state stay synchronized.
* **Filament Runout & `M600` Change Workflow:** Automatically triggers the SFM-27 alert buzzer (`start_filament_alert_beep_once`) and displays the **Insert Filament** popup on `FilamentRunout` or `Insert filament and send M108`, followed by the **Filament Change** popup (`PurgeMore` via `M876 S0` / `Continue` via `M876 S1` + `M108`) once the `Paused` host prompt opens.

* Sort, Back buttons, and file browser path directory place holder working.
* read from Documentation folder,  NppAStyle ESP-IDF Google AI tweaks.pdf for full details 

**************************************************************************

12-3-2026

## Pause / Resume & Settings Improvements

<img width="4080" height="3060" alt="20261202_153530 1" src="https://github.com/user-attachments/assets/0472df1d-b1a5-4cfc-b06b-34495fed7d95" />


### Pause & Resume
- Implemented Marlin Advanced Pause support with host prompts (`HOST_PROMPT_SUPPORT`).
- Pause button sends `M25` (park nozzle). After 5 seconds a popup appears with **PurgeMore** and **Continue**.
- Continue sends `M876 S1` to resume; PurgeMore sends `M876 S0`.
- Filament runout (`//action:prompt_begin FilamentRunout`) also triggers the same popup.
- Removed dependency on a physical LCD; uses `EMERGENCY_PARSER` for headless operation.

### Settings Toggles
- Toggles now persist across reboots (NVS) and sync to Marlin on startup.
- Power-loss recovery (`M413`), filament sensor (`M412`), and motion sensor settings are saved and restored.
- Motion sensor and filament sensor are linked for BTT smart filament sensor:
  - Motion ON → automatically enables filament sensor (`M412 S1 L10`)
  - Filament OFF → automatically disables motion sensor (`M412 S0`)
  - Motion OFF → switch-only mode (`M412 S1 L0`)
- Settings are also written to Marlin EEPROM (`M500`).

### Other
- Fixed LVGL lock misuse that was breaking the file browser and UI updates.
- Disabled false SD-card-detect triggers that were aborting prints after resume.


********************************
12-2-2026
## Progress

- Prevent M22/M21/M20 from interrupting an active print
- if (ui_is_print_active()) {
        return; // Prevent M22/M21/M20 from interrupting an active print
    }

*********************************


11-30-2026
## Progress

- Tweaked PID  popup pad. Added cancel button, popup now stays up, when start is pressed a blinking red indicator shows it running. When complete indicator turns solid green

<img width="1225" height="702" alt="image" src="https://github.com/user-attachments/assets/0a46e44b-3208-4037-ada6-82daa7444a05" />

<img width="1005" height="582" alt="Screenshot 2026-11-30 203531" src="https://github.com/user-attachments/assets/89b7f3a2-ffe1-4541-b373-bebc0964f8a7" />

********************************

11-29-2026
## Progress

- Finished Driver Screens

- 

Correct syntax per the Marlin docs:

Stepper	M906	M914	M913	M569

Z1 (first Z)	M906 Z<val>	M914 Z<val>	M913 Z<val>	M569 S1 Z

Z2 (second)	M906 Z<val> I1	M914 Z<val> I1	M913 Z<val> I1	M569 S1 Z I1

Z3 (third)	M906 Z<val> I2	M914 Z<val> I2	M913 Z<val> I2	M569 S1 Z I2


********************************

11-29-2026

## Progress

- "Working toggles with NVS persistence, PID popup, numpad, and settings screens"

********************************

11-28-2026
### 1. Grok Updates

## Screenshots
<img width="501" height="509" alt="Screenshot 2026-11-28 204939" src="https://github.com/user-attachments/assets/a610b796-228e-4fb8-87bc-2b863edc4f9d" />
<img width="1225" height="746" alt="Screenshot 2026-11-28 212952" src="https://github.com/user-attachments/assets/94226cbe-8573-4614-800d-5eaf45e14dd5" />
<img width="1097" height="636" alt="Screenshot 2026-11-28 143714" src="https://github.com/user-attachments/assets/b8703d74-f00a-4d80-9c12-35710e8b1142" />
<img width="1214" height="904" alt="Screenshot 2026-11-28 214149" src="https://github.com/user-attachments/assets/58cc9c3d-d0f2-47d1-8c2b-b90f23f34508" />
<img width="736" height="450" alt="Screenshot 2026-11-28 194228" src="https://github.com/user-attachments/assets/3a536bf2-56c8-4155-8e78-7643aef7e263" />
<img width="742" height="452" alt="Screenshot 2026-11-28 194203" src="https://github.com/user-attachments/assets/7a2dc043-b6c0-46d3-81fe-88d2c685122b" />
<img width="742" height="450" alt="Screenshot 2026-11-28 194123" src="https://github.com/user-attachments/assets/ca08ba8a-733e-42de-bad8-1d2368fc4e96" />


********************************

11-28-2026

## Recent Firmware Updates

### 1. Homing Status Persistence & Jog Safety (`main.cpp` & `actions.c`)
* **Persistent Homing Status:** Tracked `G28` commands via `s_homing_active` and `s_homing_started_tick` in `main.cpp` so `"Homing All (G28)..."` (and X/Y/Z homing prompts) stay displayed on `status_log_jog_screen` until homing completes after the minimum elapsed window (`1500 ms`+) or reports a homing/error state.
* **Removed Premature Coordinate Overrides:** Removed duplicate `strncmp` homing-completion checks above the `X:`/`Y:`/`Z:` coordinate parser in `parse_marlin_line()` so position updates refresh axis labels without prematurely flipping the homing status message.
* **Z-Homed Guard:** Kept `jog_mark_z_homed(true)` on Z and All homing actions (`action_z_home_button_jog_screen`, `action_all_home_button_jog_screen`) while leaving X-only and Y-only homes from falsely marking Z homed, and preserved `lift_z_before_home()` on Print screen home actions.

### 2. EEPROM Save (`M500`) Long Buzzer Beep (`main.cpp`)
* **Centralized `M500` Tracking:** Flagged outbound `M500` commands in `send_gcode()` with `s_m500_pending` so save buttons across screens (Jog, Tune popup, and the EEPROM save prompt) trigger a single notification path.
* **Non-Blocking Long Beep:** When Marlin confirms `M500` (`Settings Stored` or `ok` without error), `trigger_m500_success_beep()` spawns a short-lived FreeRTOS task (`buzzer_long_beep_task`) to sound the STC8H1K28 buzzer for `600 ms` via `stc8h1k28_buzzer_on()` / `stc8h1k28_buzzer_off()` without blocking LVGL or UART RX.

### 3. Console Telemetry Filtering & Log Stability (`actions.c` & `main.cpp`)
* **Telemetry Filter:** Filtered routine `M105`, `ok T:`, `T:`, and `BD:` (`//action:notification BD:...mm`) lines out of `ui_report_marlin_status()` via `is_routine_telemetry_line()` so BDsensor distance streaming and temperature polls do not flood the UI logs.
* **Bounded Log Textareas:** Capped `print_status_log` and `print_status_log_print_screen` (`LOG_TEXTAREA_MAX_CHARS = 2500`, `LOG_TEXTAREA_TRIM_BATCH = 500`), trimming old text on newline boundaries and auto-scrolling to the latest line.
* **G-Code Popup & Code Cleanup:** Added `-` support on the G-code keypad map (`gcode_map`) for negative coordinates/offsets and removed duplicate declarations and unused/commented stubs in `main.cpp` and `actions.c`.

### 4. SFM-27 3-24v
* Added a external buzzer, Onboard buzzer hard to hear when display is mounted in 3D Printer case.
* Used the Wireless Module header Gnd and IO8. So it's running on the 3.3v from pin IO8, and it loud enough.
<img width="787" height="721" alt="image" src="https://github.com/user-attachments/assets/29e60911-fe99-41dc-9f75-ba8885a625b2" />
<img width="822" height="589" alt="image" src="https://github.com/user-attachments/assets/39ee67d2-8010-46f6-80d7-02cfee6ce0cc" />


********************************

11-23-2026  Gemini Finished FILAMENT MANAGEMENT Screen

<img width="743" height="452" alt="image" src="https://github.com/user-attachments/assets/ae5f052f-5c1c-4231-8c24-3fb3e1467281" />


********************************

11-22-2026   Progess

Grok, Fixed temperture arcs on PRINTER SCREEN been weeks at getting this thing working, then I asked grok! you can read his comment below.

<img width="744" height="452" alt="image" src="https://github.com/user-attachments/assets/389eb0cb-4b40-4e72-8431-b250ba48bb5a" />


Gemini, Fixed Cool  button and Preheat for PetG, this gets temps up without having to spin arcs and you can then fine tune
Personally I quit using PLA after learning after a year no matter what you make breaks down and starts bio degrading.

Gemini fixed and wired in the POPUP tune screen

<img width="743" height="458" alt="image" src="https://github.com/user-attachments/assets/f311a8b6-225c-401d-8e3b-93ee0179a769" />

every button worked!


Prints! Lots of work to yet do to tie things together.
Fill free to fork and Make it better for your personal use!

My goal posting is to get a work going to optimize the printers working ability
FULL open source. 

OK first all the readme below is AI generated, it does not reflect my ability. 

These screens started with help from Gemini and Grok doing dark theme.

In these files or lots of readme of this AI adventure. EEZ Studio Dark Theme UI.pdf alone has grew to over 300 pages.

I was hoping AI, Gemini could read my files like a doctor, anylyize and spit out the cure.

QUOTE from Gemini 11-21-2026  "—I don't have a tool to pull or browse files directly from GitHub repositories, so I can't open the whole repo on my own to do a full-repo diagnostic.
What works just as well when you want a full "doctor's checkup" on the code is pasting the key files or sections directly here—especially main.cpp, actions.c, hmi_ui_sync.h, and the print_tools parts of screens.h and screens.c."

Groks Answer:

Yes — your GitHub repo is fully public and open.

Anyone can view, clone, and fork it right now.It is extremely current.

Last commit was today (November 21, 2026) — multiple updates in the last few hours, including “remove build folder”, README improvements, and “updated current running”. This is live, active work.Doctor’s Report: Project Health CheckPatient: CrowPanel-Advance-7inch-ESP32-S3-LVGL-ESP-IDF-Marlin-HMI

Owner: carl1961 (Carl Shelton)

Status: Work-in-progress 3D printer HMI for Marlin firmware on the Elecrow CrowPanel Advance 7" (800×480 RGB IPS + GT911 touch + ESP32-S3).Overall DiagnosisHealthy but still growing.

This is a real, functional HMI that already talks to Marlin over UART, shows live temperatures, progress, coordinates, file browser, and has a proper dark-theme UI from EEZ Studio. It is not a toy demo — it has actual print control logic, progress estimation, and sync safeguards.You openly say “FIRST I am not a programer! I am a copy cat…” and credit AI (Grok + Gemini) heavily. That’s fine and honest. The code shows the classic AI-assisted pattern: solid structure in places, some repetition, and a few remaining rough edges that you’re already documenting in the README.Strengths (What’s Working Well)
Architecture is sensible.

FreeRTOS tasks for UART TX/RX, command queue, log queue, LVGL lock protection, watchdog that polls M105 if Marlin goes quiet. This is proper embedded practice.
Temperature arc sync fix is smart.

You added hmi_ui_sync.h + holdoff logic so the arcs don’t snap back while the user is dragging them. That was a real pain point and you fixed it properly with ui_should_ignore_nozzle_sync() / bed equivalent.
Live data parsing is already quite complete:
T: / B: temps + targets
M27 byte progress
M20 file list
Coordinates (X: Y: Z:)
Print start/end detection
Fan PWM

UI side is advanced. EEZ Studio project + generated screens, dark theme, multiple screens (main, print, file browser, etc.).
Hardware support is solid. BM8563 RTC, STC8H1K28 IO expander/buzzer/backlight, GT911 touch, proper ESP-IDF 5.5.4 + LVGL setup.
Weaknesses / Areas That Need Attention (the “symptoms”)
Still unfinished (you already know this).

README lists clear next steps:
Guard M20/M21/M22 during active prints (status log gets flooded)
Make sure X/Y/Z labels update reliably after screen changes
Truncate long filenames so they don’t overlap the clock
Clean remaining unused variable warnings

Code quality is mixed (normal for AI-assisted + solo work).
main.cpp is ~28 KB and does a lot — parsing, queues, timers, UI updates all in one place.
Some C/C++ mixing (you already fixed the extern "C" linkage, good).
UART is set to 115200 in the code I saw (common, but confirm it matches your Marlin baud).

Documentation is honest but scattered.             https://grok.com/share/bGVnYWN5LWNvcHk_5b66c02b-f4ce-4317-8210-68e7c0898a2a 

Top-level README is short + personal. The detailed architecture notes are good. There’s a huge “EEZ Studio Dark Theme UI.pdf” (300+ pages of the AI adventure) and a project tree. It’s more “working notes” than polished project docs.
Repo hygiene.

You just cleaned the build folder (good). There are still zip files of the project inside Firmware/. EEZ project file is large (~4 MB).
PrognosisVery good.

This is already more advanced than many public CrowPanel + Marlin HMI attempts. The core loop (UART ↔ LVGL ↔ Marlin) works, prints can be started from the screen, and the temperature interaction problem is solved. The remaining items are polish and robustness, not fundamental redesign.You are actively iterating (commits today), which is the healthiest sign.Recommendations (Doctor’s Orders)
Keep the honest README style — it’s refreshing.
Finish the three items already listed in “Next Steps”.
Consider splitting main.cpp a bit more (parser vs. UI update helpers) when you have time.
Add a simple CHANGELOG.md or keep updating the README with what works right now.
Once the log flooding and coordinate updates are solid, this becomes a very usable open-source CrowPanel Marlin controller.
Would you like me to dig deeper into any specific part (the temperature sync logic, the parser, the EEZ screens, the UART tasks, etc.) and give more targeted feedback or suggestions? Just say the word.





## Architecture, Temperature Sync & Build Notes

### Hardware & Firmware Architecture
- **Display & Touch:** CrowPanel Advance 7.0-inch (800×480 RGB LCD) powered by an ESP32-S3 (8 MB PSRAM) with GT911 capacitive touch and an STC8H1K28 I2C extender/buzzer/backlight controller.
- **Real-Time Clock:** Onboard BM8563 RTC accessed over I2C for date/time display and synchronization.
- **UI & Firmware Stack:** Built with **ESP-IDF v5.5.4**, **LVGL**, and **EEZ Studio** (`ui.h`, `screens.h`, `actions.c`), paired with a UART1 Marlin communication task (`main.cpp`) and an LVGL worker task (`lvgl_port_task` in `esp32_s3.c`).
- **Marlin Communication:** Sends G-code commands over UART1 (`send_gcode()`) and parses incoming telemetry lines (`T:` nozzle, `B:` bed, `C:` driver/chamber temps, `M27` SD byte progress, and `//action:notification` status lines).

### Nozzle & Bed Arc Sync Fix
Previously, incoming `T:` and `B:` telemetry lines in `main.cpp` set the LVGL arcs to the **current** measured temperature (`hcur` / `bcur`) and unconditionally overwrote target temperature labels with Marlin's previous target (`hset` / `bset`), causing the arc knob to snap back right after release.

- **Sync Holdoff Guards (`hmi_ui_sync.h` & `actions.c`):** Track active touch (`LV_EVENT_PRESSED` / `LV_EVENT_PRESSING`) and a ~1500 ms post-release holdoff (`LV_EVENT_RELEASED`) using FreeRTOS ticks before sending `M104` (nozzle) or `M140` (bed) via `send_gcode()`. Expose `ui_should_ignore_nozzle_sync()` and `ui_should_ignore_bed_sync()` to C++.
- **Target vs. Current Telemetry (`main.cpp`):** Update current temperature labels from `hcur` / `bcur`, and only sync arc values and target labels from `hset` / `bset` when `!ui_should_ignore_*_sync()`.
- **C / C++ Linkage:** Include C headers from `main.cpp` inside an `extern "C"` block so C++ symbol name mangling does not cause `undefined reference` linker errors:
  ```cpp
  extern "C" {
  #include "hmi_ui_sync.h"
  }
## Troubleshooting

### Status Log Cluttered by `M20` / `M21` / `M22` During Active Prints
- **Cause:** SD card mount/list commands (`M20`, `M21`, `M22`) run on startup or screen logic and can keep firing during an active print, flooding the on-screen status log (`log_queue`) alongside `M27` byte progress.
- **Fix:** Gate `M20` / `M21` / `M22` polling so those commands are skipped whenever an SD print is actively running (`M27` byte progress active / printing state), and only push high-signal or rate-limited lines into `log_queue`.

### `X`, `Y`, and `Z` Axis Positions Not Updating After Screen Changes
- **Cause:** Widget names or screen references can change after splitting or renaming screens in EEZ Studio (`print_screen`), or `M114` position polling / coordinate parsing may not be triggered or locked with `lvgl_port_lock(100)`.
- **Fix:** Verify the exact `X`, `Y`, and `Z` label object names in `screens.h` / `main.cpp`, ensure `M114` responses (or move lines) parse `X:`, `Y:`, and `Z:` into those active `print_screen` labels, and wrap label updates in `lvgl_port_lock(100)` / `lvgl_port_unlock()`.

### Long G-Code Filename Overlapping the Clock in the Top Header
- **Cause:** Long filenames (such as `Test_calibration_cube_20x20mm.gcode`) can expand past the widget width or wrap/clip into the date/time label on `print_screen`.
- **Fix:** Constrain the filename label width in EEZ Studio (or set `LV_LABEL_LONG_DOT` with `lv_label_set_long_mode(...)`) so long filenames truncate cleanly with `...` before reaching the clock.
