# Changelog

All notable changes to this project are documented in this file. The format is
based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [0.4.0-dev]

### Added

- Forecast decoding. When the fetched response is a current-conditions JSON
  document (a `current` object with `temperature_2m`, `weather_code`, and
  optionally `is_day`), the firmware reads it instead of printing it: the top
  row shows the condition, the bottom row the temperature and how it reads
  (`Hot`, `Mild`, `Cold`), and a storm is flagged with a leading `!`. Any other
  response is printed unchanged, so a plain text `data.url` is unaffected. The
  decoder lives in `src/Weather.h` and adds no dependency.
- Weather glyphs for character displays. Up to three 5x8 on/off bitmaps (sun or
  moon, plus a cloud and rain or snow) are drawn right-aligned on the top row
  beside a decoded forecast. `DisplayDriver` gained `showGlyphs()` and
  `supportsGlyphs()`; the I2C LCD implements them with the controller's
  user-defined characters, and every other driver keeps the no-op default and
  stays text-only. The top row is fitted around the glyph columns, so text and
  artwork never overlap.
- `display.showWeatherGlyph` option, to turn those glyphs on or off. Defaults
  to `true`. Ignored when the response is not a forecast, or on a display with
  no user-defined characters.
- `local-weather-style/STYLE.md`, documenting the display's styling vocabulary
  and how external render directives map onto a two-row character panel.
- `scripts/configure_data.py`, a pre-build step that injects `data.url` and
  `data.httpTimeoutMs` as compile-time defaults, the same way
  `scripts/configure_display.py` already handles the display block. The Wokwi
  simulator does not load `config.json`, so without this it fetched the sample
  URL compiled into `Config.h` rather than the configured one. `config.json`
  stays the single source of truth: on hardware it is still read at runtime and
  overrides these defaults with the same values.
- `display.showWeatherGlyph` is injected as a compile-time default too, so the
  glyphs can be turned off in simulation as well as on hardware.

### Changed

- `data/config.json` now fetches a weather forecast for the configured
  coordinates rather than the sample text file. `config.example.json` keeps its
  generic sample URL; see [Configuration](docs/configuration.md#data) for the
  forecast form.

## [0.3.2-alpha] - 2026-08-06

### Added

- `hibernate` power mode (`power.shutdown.method = "hibernate"`): deep sleep
  plus every RTC power domain the configured wake source does not need forced
  off (RTC slow/fast memory, crystal, and the internal 8 MHz oscillator),
  cutting the chip-level sleep current roughly in half versus `deepSleep`.
  The RTC peripherals domain automatically stays powered when the trigger is a
  button or sensor, because the `ext0` wake source and the RTC pull holding the
  wake pin at a defined level live there - a press wakes the device exactly as
  in `deepSleep`. With a `timer`/`none` trigger every domain is powered off.
  Nothing the firmware keeps across a sleep lives in RTC memory (the cached
  reading and WiFi credentials are in NVS flash), so no state is lost. A
  non-RTC wake pin falls back to light sleep, same as `deepSleep`.
- `display.showFetchProgress` option. When `false`, the pre-fetch progress
  screens ("Connecting WiFi", "WiFi connected", "Fetching data") are
  suppressed and the 500 ms connected-notice hold is skipped: the display
  stays dark through the whole connect and fetch, so the backlight is lit only
  for the `displayTimeMs` result window instead of the tens of seconds a slow
  connection can take. Result and error screens always show. Defaults to
  `true`, keeping the familiar feedback (and the Wokwi simulator experience)
  unchanged.

### Changed

- `data/config.json` and `config.example.json` now ship the battery-optimized
  settings: `power.shutdown.method = "hibernate"` and
  `display.showFetchProgress = false`.
- Light sleep flushes the serial buffer before napping so log lines are no
  longer cut off when the clocks gate down.

## [0.3.1-alpha] - 2026-08-01

### Fixed

- A presence sensor (`action.type = "sensor"`) now triggers a fetch in the
  always-on (`none`) power mode. The polling loop only read the button, so a
  sensor-triggered configuration on steady power never fetched at all; the
  sensor is now polled with the same edge detection as the button and must
  release before it can trigger again.
- `action.sensor.holdMs` is now enforced. The dwell time was documented and
  parsed but never used, so any noise blip on the sensor pin - including one
  that woke the device from light or deep sleep - ran a full fetch cycle. A
  sensor hit now counts only after the pin stays active for `holdMs`; a blip
  that wakes the device sends it straight back to sleep.
- Deep sleep with a sensor trigger now enables the RTC pulldown on the wake
  pin, matching what the button path already did. Without it the pin floated
  once the digital GPIO block powered down, and noise on the floating `ext0`
  input woke the device repeatedly - draining the battery it was sleeping to
  protect.
- OTA `window` mode no longer blanks the display immediately when the update
  window is skipped. After a failed fetch (WiFi down) the skipped window still
  reported that it had held the device awake, so the cached value was cleared
  the instant it was shown; a skipped window now falls back to the normal
  `display.displayTimeMs` hold.

## [0.3.0-alpha] - 2026-07-13

### Added

- Low-power baseline pass at boot (`src/Power.h`, run from `setup()` as
  `power::begin`), independent of the sleep strategy, that closes two idle leaks:
  - **Unused peripherals off.** This is a WiFi-only firmware, so the Bluetooth
    controller is stopped (`btStop`) rather than left clocked. The SAR ADC is
    left in its default unpowered state - the firmware performs no `analogRead`,
    so it never acquires the ADC power domain and there is nothing drawing on it.
    The I²C/SPI/UART buses are only ever started by the driver that uses them, so
    an unused bus is never brought up in the first place (nothing to tear down).
  - **No floating GPIOs.** Every GPIO the active configuration does not drive is
    tied to a defined level with an internal pulldown (`INPUT_PULLDOWN`). A
    floating input picks up noise that both radiates EMI and burns current in the
    input buffer as it toggles around the logic threshold; pulling it low removes
    both. The used-pin set is derived from the configuration (trigger pin plus the
    display wiring for the active driver family - I²C, parallel, or SPI), so pins
    in use are skipped. Flash pins (6-11), the UART0 log pins (1, 3), and the boot
    strapping pins (0, 2, 5, 12, 15) are never touched; input-only pins (34-39)
    have no internal pulldown and are reported but left to an external resistor.
- Optional per-pin diagnostic dump (`power::configureUnusedPins(cfg, true)`)
  listing each managed GPIO as used or unused and the state the pass left it in,
  as a portable stand-in for the newer IDF `gpio_dump_io_configuration` this core
  does not provide. Off by default so normal boots stay quiet.

## [0.2.4-alpha] - 2026-07-12

### Added

- Case statement in `showScreen` with conditions to determine the screen
  output. This allows for all data output to the screen to be edited in
  one place instead of finding the several lines where function is called
  in order to customize the data output to the display.

### Fixed

- Battery drain from the WiFi radio being left on when idle. After a fetch in
  the always-on (`none`) polling mode - or after a failed connect, which kept
  retrying in the background - the radio stayed powered indefinitely, drawing
  tens of mA and emptying a 4xAA pack in about a day. The radio is now powered
  off once a fetch cycle completes in the polling loop, before light sleep, and
  before deep sleep, and is brought back on demand by the next fetch. OTA
  builds keep the radio up where the update listener needs it.

### Changed

- The always-on (`none`) polling mode now runs the CPU at 80 MHz instead of
  240 MHz, roughly halving the idle awake current. The sleep modes keep the
  full clock so a fetch completes quickly and the device gets back to sleep.
- The boot log now prints the active power mode
  (`Power: shutdown method '...'`) and warns when the firmware falls back to
  the always-on default because no `config.json` was found on LittleFS - the
  state that silently drains a battery pack in about a day.

## [0.2.3-alpha] - 2026-06-24

### Changed

- The switch-gated OTA build now publishes `firmware.bin`, `manifest.json`, and
  `checksums.txt` as assets on a rolling `firmware-latest` GitHub Release instead
  of committing them under `firmware/`. The build artifacts are no longer tracked
  in the repo; a run commits only the removal of the `firmware/on` switch. A
  device points `ota.proxyUrl` at the release manifest download URL
  (`.../releases/download/firmware-latest/manifest.json`). Assets are uploaded as
  individual downloadable files (not a zipped Actions artifact) and the rolling
  tag exists from the first publish, avoiding the two issues that retired the
  earlier release approach.
- `update-esp32.sh --published` now fetches the release asset (tag override
  `TAG`, default `firmware-latest`) rather than a committed raw URL (`BRANCH`).

### Fixed

- The `proxy`/`periodic` OTA client now follows HTTP redirects when fetching the
  manifest and the firmware image, so GitHub Release download URLs (which 302 to
  the asset CDN) work on-device. Raw hosts that serve directly are unaffected.

## [0.2.2-alpha]

### Changed

- Reworked the OTA build pipeline to a switch-gated workflow. A run builds only
  when a `firmware/on` switch file is set, then commits `firmware.bin` and a
  `manifest.json` under `firmware/` (and clears the switch), so a device pulls the
  image from a stable raw URL instead of a GitHub Release. This replaces the prior
  release/artifact approach, whose `releases/latest` URL did not exist until a
  tag was pushed and whose build artifact was a non-downloadable zip.
- The `update-esp32.sh` helper now pushes the local build by default, with a
  `--published` option to fetch the committed firmware image.

### Documentation

- Marked the pull-based OTA modes (`proxy`, `periodic`) and their build pipeline
  as a work in progress; the `window` push path remains the supported method.

### Fixed

- OTA pushes (espota / `pio run -t upload --upload-port <ip>`) no longer fail with
  "No response from device" while the listener is up. The ESP32's default WiFi
  modem sleep dropped the incoming OTA invitation; the firmware now disables WiFi
  sleep whenever the OTA listener is active, so the upload handshake completes.
- Corrected the OTA push documentation: the previous `arduino-cli upload --network`
  example was not valid (it only printed help). The guide now uses `espota.py` /
  `scripts/update-esp32.sh` / PlatformIO, targets the device IP rather than the
  `.local` mDNS name (which needs a resolver many Linux/container hosts lack), and
  explains that the device only answers while its OTA window is open (or
  continuously in `none` power mode).

## [0.2.1-alpha]

### Fixed

- A button or sensor on a non-RTC-capable GPIO (for example GPIO 5) no longer
  fails to wake the device. Deep-sleep `ext0` wake only works on RTC-capable
  pins, so a non-RTC trigger pin would sleep forever. The firmware now detects
  this and transparently uses light sleep (which wakes from any GPIO) for such
  pins, and light-sleep wake now uses GPIO level wake instead of `ext0`. Any
  valid input pin works; RTC pins still get full deep sleep for the lowest power.

## [0.2.0-alpha]

### Added

- Optional over-the-air (OTA) firmware updates, opt-in from `config.json` with
  `uploadMethod = "ota"`. The pre-build script `scripts/configure_upload.py`
  reads the key and defines the `ARDUINO_OTA` build flag, compiling in the OTA
  service in `src/Arduino_ota.h`; the default `usb` build pulls in no OTA code.
- Battery-friendly OTA that stays compatible with deep sleep: instead of staying
  awake to listen, the device offers a single update opportunity in the active
  window right after a fetch, then sleeps. An `ota` config block selects the
  behavior with `ota.mode`:
  - `window` - passively listen for a pushed update for `ota.windowMs`
    (espota / `arduino-cli upload --network`), with an optional `ota.password`.
  - `proxy` - actively pull from `ota.proxyUrl`: check a small JSON manifest and,
    when it advertises a newer build, download and flash the firmware image, then
    reboot. The installed version is tracked in NVS so a build is applied once.
  - `periodic` - for steady (wall) power: pull from the manifest on a recurring
    `ota.refreshMs` timer (default 1 hour) rather than only after a fetch, so the
    firmware stays current automatically. Requires the always-on (`none`) power
    mode; degrades to per-fetch `proxy` checks in a sleep mode.
  In the always-on (`none`) power mode the listener instead runs continuously.
- GitHub Actions workflow (`.github/workflows/build-firmware.yml`) that builds
  the firmware with PlatformIO and publishes the proxy assets: a build artifact
  on every push to `main`, and on a version tag a release containing
  `firmware.bin`, a `manifest.json` (consumed directly by proxy mode via the
  stable `releases/latest/download/...` URL), and `checksums.txt`.
- `scripts/update-esp32.sh` to push a released build to a device over WiFi during
  its OTA window (the manual companion to proxy mode).
- WiFi credentials are now provisioned once over USB into NVS, so distributed and
  OTA-pulled binaries carry no network secrets: later builds can ship a
  `config.json` with an empty `wifi.ssid` and the device uses the stored
  credentials. The device also records the version and time of the last proxy
  install in NVS.
- Installation guide sections for installing PlatformIO Core per OS (with an
  arduino-cli alternative), a how-to for the USB and OTA upload workflows
  (including the proxy manifest format), the automated build/release pipeline,
  and the credential-provisioning security model.

## [0.1.0-alpha]

### Added

- Display drivers for the SSD1306 OLED (`oled_ssd1306`), Grove SH1107 OLED
  (`oled_sh1107`), parallel character LCD (`lcd`, 16x2 / 20x4), ILI9341 TFT
  (`tft_ili9341`), ILI9341 touch screen (`tft_ili9341_touch`), and MAX7219 LED
  dot-matrix (`matrix_max7219`). Each is gated behind a build flag so the default
  firmware still compiles with no extra libraries.
- Config-driven, plug-and-play builds: the pre-build script
  `scripts/configure_display.py` reads the `display` block from
  `data/config.json` and automatically selects the driver build flag, installs
  the matching library, and bakes in the display defaults. Selecting a display is
  now just editing `config.json` and rebuilding, with no `platformio.ini` or
  `Config.h` edits.
- The configured display now also works in the Wokwi simulator, which does not
  load `config.json` at runtime: the script injects the display settings as
  compile-time defaults so the firmware drives the configured display in
  simulation.
- Optional display-wiring keys in `config.json` for the non-I²C drivers:
  `display.parallel` (parallel LCD pins), `display.spi` (SPI cs/dc/rst pins),
  `display.rotation` (ILI9341 orientation), and `display.matrixDevices`
  (chained MAX7219 modules).

### Changed

- The built-in display defaults in `Config.h` are now derived from compile-time
  macros injected by the build script, falling back to the reference `lcd_i2c`
  circuit when the script does not run.

## [0.0.0-alpha]

### Changed

- Adopted the standard PlatformIO project layout: program sources moved into
  `src/`, fixing the "Nothing to build" error. `config.json` now lives in the
  standard `data/` folder and is written to LittleFS by `uploadfs`, replacing the
  root-staging build script.
- Button and sensor triggers are now strictly action-gated: a cold power-on leaves
  the display off and fetches only when the action fires, instead of fetching
  automatically on boot.
- The display is now lit only while showing a fetch result. After
  `display.displayTimeMs` it turns off and the device idles dark until the next
  action, in every power mode. (Previously the last result stayed on screen.)
- Consolidated the display-window timing onto the single `display.displayTimeMs`
  key and removed the redundant `power.shutdown.delayMs`.

### Fixed

- Corrected the built-in default data URL, which pointed at a branch that returned
  HTTP 404 in simulation (where `config.json` is not loaded).
- A non-OK HTTP response (e.g. 404) is now treated as a failed fetch and falls
  back to the cached value, instead of displaying the error-page body as data.
- The built-in default shutdown method is now `none` (always-on button polling)
  so a button press reliably triggers a fetch on any setup, including the Wokwi
  simulator, where deep-sleep `ext0` wake did not resume the device. Deep sleep
  remains available as the battery-saving mode via `config.json`.

## [0.0.0-local]

### Added

- Low-power operation: the device fetches data, displays it for a configured
  window, then enters deep sleep and wakes on a button, sensor, or timer.
- Offline cache: the last successful reading is stored in non-volatile memory and
  shown after a brief notice when a fetch fails. The first run with no cached
  value shows `Fetch memory: <none>`.
- File-based configuration via `config.json` on LittleFS, covering WiFi, data
  source, display, trigger action, timing, and shutdown method. All options have
  built-in defaults.
- Display abstraction with a built-in I²C LCD driver and a serial fallback for
  unaccounted display types, plus an external-handler hook.
- PlatformIO build configuration, Wokwi circuit definition, and installation and
  configuration guides.

### Changed

- The fetch-trigger button moved to an RTC-capable GPIO so it can wake the device
  from deep sleep.
