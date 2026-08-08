# Local Weather Style

How the weather MCP server's render directives map onto this application's GUI.
Read this file before applying a new set of directives, then update the values
in [Applying Directives](#applying-directives) to match what the server
returned.

## Application Architecture

This is not a windowed desktop GUI. The "GUI" is a character display driven by
ESP32 firmware, so every directive has to be translated out of pixels and colors
and into the three things a 16x2 character panel can actually vary: the text in
its two rows, the state of its backlight, and eight user-defined characters.

| Layer             | File                                                        | Role                                                               |
| ----------------- | ----------------------------------------------------------- | ------------------------------------------------------------------ |
| Configuration     | `src/Config.h`                                              | `AppConfig` defaults, overridden by `config.json` on LittleFS.     |
| Runtime config    | `data/config.json`                                          | The file flashed to LittleFS with `pio run -t uploadfs`.           |
| Display drivers   | `src/Display.h`                                             | `DisplayDriver` interface plus one class per panel type.           |
| Weather decoding  | `src/Weather.h`                                             | Turns a fetched payload into row text and a glyph set.             |
| Program flow      | `src/main.cpp`                                              | Connect, fetch, hand the result to the display, power down.        |
| Persistence       | `src/Storage.h`                                             | NVS cache of the last good reading, for the offline fallback.      |
| Power             | `src/Power.h`                                               | Sleep and idle-current handling.                                   |
| Build-time inject | `scripts/configure_display.py`, `scripts/configure_data.py` | Mirror `config.json` into compile-time defaults for the simulator. |

The display layer is an abstraction on purpose. `DisplayDriver` is the contract;
`LcdI2cDisplay` is the always-compiled implementation, and the OLED, parallel
LCD, TFT, and LED matrix drivers compile only behind their build flags. Styling
changes therefore belong in the interface plus `LcdI2cDisplay`, with a graceful
no-op default on the interface so an unbuilt driver never breaks the build.

## Current Styling

The panel has no color, no font, and no layout grid. Its full styling vocabulary
is:

| Style axis   | Mechanism                           | Current behavior                                        |
| ------------ | ----------------------------------- | ------------------------------------------------------- |
| Row 1        | `showLines(line1, line2)`           | A label or the weather condition.                       |
| Row 2        | `showLines(line1, line2)`           | The value, truncated with an ellipsis to fit.           |
| Backlight    | `setBacklight(bool)`, `powerOff()`  | Lit only while a result is on screen, dark when idle.   |
| Glyphs       | `showGlyphs(...)` over `createChar` | Up to three 5x8 on/off bitmaps, right-aligned on row 1. |
| Text fitting | `display_detail::fitLine`           | Collapses newlines, trims, truncates to `columns()`.    |

Three conventions the code already follows, which any styling change must keep:

- **Every screen is a numbered case.** `showScreen()` in `src/main.cpp` selects
  both rows inside one `switch`, so all output text lives in one place. Add a
  case rather than printing from somewhere else.
- **Dark is the resting state.** The display is turned off between results to
  save battery. No styling change may leave the backlight lit while idle, and
  none may light it for anything other than a result.
- **Unrecognized input degrades, it does not fail.** A missing `config.json`, an
  unbuilt driver, and an unknown glyph name all fall back to something that
  still runs.

## Translating Directives

The server describes a pixel GUI. This application has none, so each directive
is honored by the nearest thing the panel can express.

| Server directive            | Translation here                                                                                                                                                                                                                                     |
| --------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `Render Background: day`    | The `sun` glyph leads the draw set.                                                                                                                                                                                                                  |
| `Render Background: night`  | The `moon` glyph leads the draw set. The backlight is not dimmed to match, because an unlit character panel is unreadable rather than atmospheric.                                                                                                   |
| `Render Tone: hot`          | Row 2 reads `Hot` after the temperature.                                                                                                                                                                                                             |
| `Render Tone: medium`       | Row 2 reads `Mild` after the temperature.                                                                                                                                                                                                            |
| `Render Tone: cold`         | Row 2 reads `Cold`, and the overcast overlay becomes `snow` instead of `rain`.                                                                                                                                                                       |
| `Precipitation Use: sunny`  | No overlay. The day or night glyph stands alone.                                                                                                                                                                                                     |
| `Precipitation Use: cloudy` | `cloud` is added, then `rain` or `snow` per the tone.                                                                                                                                                                                                |
| `Precipitation Use: stormy` | Same draw set as `cloudy`, and row 2 is prefixed with `!` so the severity still reads with the glyphs turned off.                                                                                                                                    |
| `Copy Paste Assets`         | Skipped. The directive gates asset use on a game-like GUI, and a two-row character panel is not one.                                                                                                                                                 |
| `Draw SVG Set`              | The server's SVG names are the glyph names: `sun.svg` becomes the `sun` bitmap, and so on. The markup itself cannot be shown on this hardware.                                                                                                       |
| `Add SVG Tool`              | Honored as `weather::glyphBitmap()` in `src/Weather.h`, which takes a draw-set name and returns its bitmap. The firmware groups behavior in classes, so the drawing entry point is a method, `DisplayDriver::showGlyphs()`. No dependency was added. |

### Why On/Off and Not SVG

An HD44780 controller stores eight user-defined characters, each a 5x8 grid of
pixels that are either on or off. There is no grayscale, no anti-aliasing, and
no scaling. A glyph is therefore eight bytes, one per row, with the low five
bits selecting the lit pixels. That is the only "graphic" this panel supports,
and it is what the server's SVG draw set has to collapse into.

The glyphs can be turned off with `display.showWeatherGlyph`. When off, the row
is text only and the reading loses nothing that is not also stated in words.

## Applying Directives

Update this section every time the render API is called.

| Directive         | Value last returned    |
| ----------------- | ---------------------- |
| Render Background | `day`                  |
| Render Tone       | `medium`               |
| Precipitation Use | `cloudy`               |
| Draw Set          | `sun`, `cloud`, `rain` |

These are recorded, not hardcoded. The firmware decodes the tone and
precipitation from each fetched payload at runtime, so the panel follows the
live weather rather than the values above; the table is here so the next call
can be compared against the last.

Steps to apply a new set:

1. Confirm `data.url` in `data/config.json` still points at the forecast
   endpoint for the intended coordinates. That URI is what makes the runtime
   values track the location the directives were rendered for.
2. If the server introduces a draw-set name the firmware does not know, add its
   bitmap to `weather_detail` in `src/Weather.h` and its name to
   `glyphBitmap()`. An unknown name draws a blank column, so a missing bitmap
   degrades quietly rather than failing the build.
3. If a directive changes a label rather than a glyph, edit the matching case in
   `showScreen()` so all screen text stays in the one `switch`.
4. Record the new values in the table above.

## Constraints

Any styling change has to survive these, which are properties of the hardware
rather than preferences:

- **Sixteen columns.** Row text is truncated with an ellipsis past
  `display.columns`, and each glyph spends one of those columns. `showScreen()`
  reserves the glyph columns before fitting row 1, so the two never collide. The
  widest draw set is three glyphs plus a space, which leaves twelve columns for
  the condition label. Keep new labels inside that or they will be truncated.
- **The simulator never reads `config.json`.** Anything the panel's styling
  depends on has to be mirrored into a compile-time default by the pre-build
  scripts, or the simulator will show something the config does not describe.
- **Eight custom characters.** The controller holds eight, and slot 0 is left
  alone so a glyph is never written as a zero byte. The draw set is capped at
  three, well inside that.
- **CGRAM writes move the cursor.** Every `createChar` has to land before the
  cursor is positioned, or the last slot load undoes the `setCursor`.
- **The backlight is the power budget.** It dominates awake-time draw, so
  `display.displayTimeMs` bounds how long any styling is visible at all.
- **Config may be absent.** `loadConfig()` falls back to compiled-in defaults
  when `config.json` is missing or malformed, so every styling option needs a
  default that produces a working screen.
- **Text-only panels exist.** `SerialDisplay` and the LED matrix driver cannot
  draw a glyph. `supportsGlyphs()` reports that, and `showGlyphs()` defaults to
  a no-op, so they stay correct and simply show the text.
- **The payload may not be weather.** `weather::parse()` rejects anything it
  does not recognize and the firmware shows the raw value instead, so pointing
  `data.url` back at a plain text file keeps working.
