# Wokwi for VS Code - Quickstart

Run the firmware in a simulated ESP32 circuit, right inside VS Code - no physical
hardware needed. This guide assumes you have never used Wokwi before.

The repo already includes everything the simulator needs:

- `diagram.json` - the virtual circuit (ESP32 + LCD + button)
- `wokwi.toml` - tells Wokwi which compiled firmware to run

You only have to build the firmware once and press play.

## Prerequisites (one-time)

1. **Wokwi Simulator** extension - installed.
2. **PlatformIO IDE** extension - used to compile the firmware. Install it from the
   VS Code Extensions panel (search "PlatformIO IDE") if you do not have it. After
   it installs, let it finish setting up and reload VS Code when prompted.

## Step 1 - Activate your free Wokwi license (one-time)

The extension needs a free license for personal/educational use.

1. Press `F1` (or `Ctrl+Shift+P`) to open the Command Palette.
2. Type **`Wokwi: Request a new License`** and press Enter.
3. Your browser opens wokwi.com. Sign in (or create a free account) and click the
   button to authorize. The page sends you back to VS Code and the license is
   saved automatically.

You only do this once per machine.

## Step 2 - Build the firmware

Wokwi runs the *compiled* firmware, so build it first.

**Easiest way:** click the **checkmark (✓) icon** in the blue PlatformIO toolbar at
the bottom of the VS Code window. This runs a build.

**Or** via the Command Palette: `F1` → **`PlatformIO: Build`**.

**Or** in the terminal:

```bash
pio run
```

Wait for `SUCCESS` in the terminal. This creates the files `wokwi.toml` points to:

```
.pio/build/esp32dev/firmware.bin
.pio/build/esp32dev/firmware.elf
```

> Rebuild (repeat this step) any time you change the `.ino` or `.h` files. Wokwi
> always runs the last build, not your unsaved edits.

## Step 3 - Start the simulator

1. Open `diagram.json` in the editor (optional, but it shows the circuit).
2. Press `F1` → **`Wokwi: Start Simulator`**.

A panel opens showing the ESP32 board, the LCD, and the green button. The LCD stays
**dark** - the firmware does not light it or fetch until the action fires.

## Step 4 - Use it

- On power-up the device does **not** fetch automatically, and the LCD stays off. It
  waits, polling the button.
- **Click the green button** in the diagram to run a fetch. The LCD lights up, the
  device connects to WiFi, fetches the data file, and shows the result. (Wokwi's
  `Wokwi-GUEST` network has real internet access, so the live fetch works in the
  simulation.)

  With the shipped `data.url`, that result is a live weather reading. The top row
  shows the condition and the weather glyphs, the bottom row the temperature and
  how it reads:

  ```text
  +----------------+
  |Partly Cldy  123|     1 2 3 = the sun, cloud, and rain glyphs
  |66F Mild        |
  +----------------+
  ```

  The glyphs are user-defined LCD characters, which the simulated LCD1602
  supports. Set `display.showWeatherGlyph` to `false` (and rebuild) for a
  text-only readout.
- The result stays on screen for `display.displayTimeMs` (default 10 s), then the LCD
  turns off again and waits. Click the button any time to fetch again.
- The **serial monitor** appears in the simulator panel. It prints the boot, WiFi,
  and fetch messages.

On power-up the serial monitor prints:

```
Boot (wake cause: 0).
Idle: waiting for action to fetch.
```

After you click the button, a healthy fetch prints:

```text
Connected. IP: 10.13.37.2
Fetched data: {"latitude":40.71,"longitude":-74.01,"current":{"time":"2026-08-07T20:00","temperature_2m":66.0,"weather_code":2,"is_day":1}}
```

The serial monitor prints the raw response; the LCD shows the decoded reading.
With a plain text `data.url` the two match, because nothing is decoded.

> **Why no deep sleep in the simulator?** The built-in defaults use the always-on
> polling mode so the button reliably triggers a fetch in Wokwi. Deep sleep (with
> button wake) is the battery-saving mode for real hardware - enable it in
> `config.json` with `power.shutdown.method = "deepSleep"`. See
> [configuration.md](configuration.md).

To stop, press `F1` → **`Wokwi: Stop Simulator`** (or close the panel).

## Notes

- **Configuration in simulation:** the simulator does not load `config.json` at
  runtime, but the pre-build scripts read it at build time and bake the settings that
  matter into the firmware: `scripts/configure_display.py` handles the `display`
  block, and `scripts/configure_data.py` handles the `data` block (the fetch URL and
  timeout). So editing `data/config.json` and rebuilding is enough to change either
  the display or what gets fetched in simulation - no `Config.h` edits. Match the
  `diagram.json` part to the display you select.

  The rest of `config.json` is not baked in, so in simulation those keys keep their
  built-in defaults. That is deliberate for the two that matter: the always-on power
  mode (so the button reliably triggers a fetch) and `showFetchProgress`, which stays
  `true` so you can watch the connect and fetch happen.
- **Button only:** the firmware never fetches on its own. The LCD stays dark until you
  click the button; it lights up to show the result, then turns off after the display
  window (`display.displayTimeMs`).
- **A dark LCD is normal:** between fetches the display is intentionally off to save
  power. Click the button to wake it.
- **Deep sleep:** not used by default (see the note in Step 4). When enabled in
  `config.json` for hardware, the device sleeps after the display window and the
  button press wakes it to fetch again.

## Troubleshooting

| Symptom                                          | Fix                                                                                                                                                         |
| ------------------------------------------------ | ----------------------------------------------------------------------------------------------------------------------------------------------------------- |
| "Cannot find firmware" / file not found          | Run **Step 2** (build) first. Confirm `.pio/build/esp32dev/firmware.bin` exists.                                                                            |
| `Wokwi: Start Simulator` is missing              | The extension is not installed/enabled, or VS Code needs a reload.                                                                                          |
| License / activation prompt keeps appearing      | Re-run **`Wokwi: Request a new License`** and complete the browser step.                                                                                    |
| LCD is dark                                      | Expected while idle. Click the button to fetch. If it stays dark after a click, rebuild (Step 2) and restart the simulator.                                 |
| No data, only a connection error                 | The data URL may be unreachable. Check `data.url` in `data/config.json`, then rebuild - the build log prints the baked-in URL as `configure_data: url=...`. |
| Weather glyphs show as blank or stray characters | Rebuild and restart. The glyphs are user-defined characters loaded at draw time, so a stale binary can disagree with the current draw set.                  |
| Changes do not appear                            | Rebuild (Step 2). Wokwi runs the compiled binary, not the open editor.                                                                                      |
