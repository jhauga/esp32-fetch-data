# TODO

Planned work for esp32-fetch-data, grouped by kind. Items are unordered within
a section unless noted. See [CHANGELOG.md](CHANGELOG.md) for completed work.

## Current

Work in progress or next up, in rough priority order.

- [ ] Finalize the pull-based OTA modes (`proxy`, `periodic`) and the
      switch-gated build pipeline (`.github/workflows/build-firmware.yml`).
      Both are marked WIP in the docs and README; the `window` push path is the
      only supported update method today. Exit criteria: a device pointed at
      the rolling release manifest converges on a new build unattended, and the
      WIP banners come out of `docs/installation.md`, `docs/configuration.md`,
      and `README.md`.
- [ ] Implement or remove `action.refreshOnAction`. The key is parsed
      (`src/Config.h`) and documented in `docs/configuration.md` ("re-fetch on
      each trigger rather than re-showing the cached value") but never read by
      `src/main.cpp`, so every trigger always re-fetches. Same class of gap as
      the `sensor.holdMs` bug fixed in 1.0.0-alpha.0.3.1. Either honor `false`
      by showing the cached value without a network cycle, or drop the key
      from config, docs, and the example file.
- [ ] Fix `action.type = "none"` in the always-on power mode. `setup()` runs
      one fetch at boot, but `runPollingLoop()` only refreshes on the timer
      when `actionType == Timer`, so a `none` action never fetches again. The
      docs table says `timer.intervalMs` applies to "timer/none actions" -
      make the polling loop treat `none` like `timer` (the deep-sleep path
      already does).

## Bug fixes

Defects found while reading the source; each needs a hardware or Wokwi check
before and after.

- [ ] Handle display init failure. `setup()` ignores the return value of
      `g_display->begin()`, so a failed OLED init (`Ssd1306Display` /
      `Sh1107Display` return `false`) leaves the firmware driving dead
      hardware. Fall back to `SerialDisplay` when `begin()` fails so the
      device stays observable, matching the unknown-type fallback in
      `createDisplay()`.
- [ ] Debounce the button in the polling loop. `runPollingLoop()` samples the
      pin every 20 ms with plain edge detection; contact bounce on release can
      read released-then-pressed across two iterations and trigger a second
      fetch. A short debounce window (or requiring N stable reads) removes it.
- [ ] Guard against a held trigger in light sleep. GPIO level wake re-fires
      immediately if the button or sensor is still active when the loop
      re-enters `esp_light_sleep_start()`, running back-to-back fetch cycles
      for as long as the pin is held. Wait for release (like the polling loop
      does for the sensor) before re-arming the wake source.
- [ ] Bound the fetch body size. `fetchData()` reads the whole response with
      `http.getString()`; a misconfigured URL that returns a large file can
      exhaust heap and reset the device. Cap the read (the display shows tens
      of characters) or stream and truncate.

## Improvements

Quality and robustness work on behavior that already exists. Nothing here is
broken today, but each item removes a limitation or a maintenance risk.

- [ ] Add a plain compile check to CI. The only workflow is the switch-gated
      firmware publish, which does nothing on ordinary pushes, so a commit
      that breaks the build is not caught until someone builds locally. Add a
      job (or separate workflow) that runs `pio run` on every push and pull
      request, ideally in a matrix that also compiles each optional display
      driver flag so the `#ifdef`-gated code stays buildable.
- [ ] Add unit tests for the pure logic. `sanitizeData()`,
      `display_detail::fitLine()`, the config parsers
      (`parseAction`/`parseShutdown`/`parseOtaMode`/`parseAddress`), and the
      OTA version comparison are all host-testable with PlatformIO's `native`
      environment; today the project has no tests at all.
- [ ] Make sensor polarity configurable. The button has `activeLow` but the
      sensor is hard-coded active-high in `sensorHoldSatisfied()`,
      `actionWakeLevel()`, and the deep-sleep pull setup. An
      `action.sensor.activeLow` key would support active-low presence sensors
      without rewiring.
- [ ] Use the full height of multi-row displays. `showScreen()` renders two
      lines everywhere, so a 20x4 panel leaves half the screen blank. Let the
      result screen wrap the fetched value across the remaining rows.
- [ ] Optional TLS certificate validation for fetch and OTA. The proxy client
      deliberately uses an insecure TLS client so no CA bundle ships; add an
      opt-in config key for a CA (or public-key pin) for deployments that need
      verified transport, keeping insecure as the zero-config default.
- [ ] Scroll long values on the MAX7219 matrix. `Max7219Display` prints static
      text only (a scroll needs repeated `displayAnimate()` calls from the
      main loop, as its own comment notes), so anything longer than the chain
      is truncated with an ellipsis on a display made for marquees.
- [ ] Deduplicate the line-fitting logic. `sanitizeData()` in `main.cpp` and
      `display_detail::fitLine()` both collapse newlines and trim; a single
      shared helper would keep the two from drifting.

## New features

Capabilities the firmware does not have yet. Each should stay opt-in from
`config.json` and preserve the low-power, action-gated design.

- [ ] Touch input for `tft_ili9341_touch`. The driver renders identically to
      the non-touch TFT and the comments defer touch to "the action
      subsystem", but no touch handling exists anywhere - the panel currently
      behaves exactly like the non-touch one. Add a touch trigger (e.g.
      `action.type = "touch"`) using the XPT2046 controller, or scope the
      driver back to display-only in code comments and docs.
- [ ] JSON field extraction from the fetched payload. ArduinoJson is already a
      dependency; a `data.jsonPath` (or simple key) setting would let the
      device fetch a JSON API and display one field instead of requiring a
      plain-text endpoint.
- [ ] Multiple data sources. Accept an array under `data` and cycle through
      sources on each trigger (or map sources to rows), so one device can
      show more than one reading.
- [ ] On-device provisioning fallback. When no WiFi credentials exist in
      config or NVS, start a temporary access point with a small captive
      config page so a device can be provisioned without a USB flash. Keep it
      opt-in to preserve the battery model.
- [ ] Battery level reporting. An optional ADC read of a divider on VBAT,
      shown briefly or appended to the result screen. Needs care with the
      power baseline, which currently assumes the SAR ADC domain is never
      acquired.

## Ideas

Unscoped; promote to a section above before starting.

- Low-battery behavior: skip the fetch and deep-sleep longer below a
  configured threshold (depends on battery level reporting).
- `ext1` multi-pin wake so several buttons or sensors can each trigger a
  fetch, with per-pin data sources.
- A display saver for the always-on mode on OLED panels (pixel shifting) if a
  deployment keeps the result on screen for long windows.
- Publish the Wokwi simulation state alongside releases so the simulator link
  always matches the released firmware version.

## Documentation

Places where the docs have drifted from the source. Doc-only changes; no
firmware behavior is affected.

- [ ] Fix the Arduino IDE sketch instructions in `docs/installation.md`: they
      say to copy "the three `.h` files" from `src/`, but there are five
      (`Config.h`, `Display.h`, `Power.h`, `Storage.h`, `Arduino_ota.h`).
- [ ] Fix the upload note in `docs/configuration.md`: it says to run
      `uploadfs` "after editing the root `config.json`", but the runtime file
      lives at `data/config.json` (the root holds only `config.example.json`).
- [ ] Add `ota.refreshMs` to the full schema block in
      `docs/configuration.md`; the options table documents it but the schema
      example omits it.
- [ ] Reconcile the NVS inventory in `docs/installation.md` ("stores only
      three things") with `src/Storage.h`, which keeps five keys across four
      concerns (last data, OTA version, install time, SSID, password).
- [ ] Keep the GitHub Pages site (`index.html`) in step with the README and
      docs; note in the release checklist that it is updated by hand.
