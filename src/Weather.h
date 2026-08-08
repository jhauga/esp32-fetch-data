// Weather.h
// Decodes a fetched forecast payload into the two rows of text and the on/off
// glyph set a character display can actually render.
//
// The fetch path stays generic. parse() returns false for any payload it does
// not recognize, and main.cpp then shows the raw value exactly as it did
// before, so pointing data.url back at a plain text file still works. Only a
// recognized forecast is styled as one.
//
// The payload shape is the Open-Meteo current-conditions response, which is a
// few hundred bytes and needs no key or custom header -- small enough that the
// existing whole-body read stays safe on the ESP32 heap. See
// local-weather-style/STYLE.md for how the weather MCP server's render
// directives map onto the values produced here.
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

namespace weather {

// Longest draw set the display is asked for: the day or night glyph, the cloud,
// and the rain or snow overlay. The HD44780 holds eight custom characters, so
// this stays well inside what the controller can store.
constexpr uint8_t kMaxGlyphs = 3;

// Height of one custom character, in rows. Each row is one byte with the low
// five bits selecting the lit pixels.
constexpr uint8_t kGlyphRows = 8;

namespace weather_detail {

// 5x8 on/off bitmaps. There is no grayscale and no scaling on this controller,
// so the server's SVG draw set collapses to exactly these five names.
const uint8_t kSun[kGlyphRows] =
    {0x00, 0x11, 0x0E, 0x1F, 0x1F, 0x0E, 0x11, 0x00};
const uint8_t kMoon[kGlyphRows] =
    {0x06, 0x0C, 0x1C, 0x1C, 0x1C, 0x1C, 0x0C, 0x06};
const uint8_t kCloud[kGlyphRows] =
    {0x00, 0x06, 0x0F, 0x1F, 0x1F, 0x0E, 0x00, 0x00};
const uint8_t kRain[kGlyphRows] =
    {0x0A, 0x0A, 0x00, 0x14, 0x14, 0x00, 0x0A, 0x0A};
const uint8_t kSnow[kGlyphRows] =
    {0x00, 0x0A, 0x04, 0x1F, 0x04, 0x0A, 0x00, 0x00};

// Fahrenheit thresholds, matching the buckets the weather server categorizes
// into, so the tone shown here agrees with the tone it renders from.
constexpr float kHotThresholdF = 80.0f;
constexpr float kColdThresholdF = 32.0f;

// WMO code ranges. The server works from prose ("thunder", "rain", "overcast");
// the codes are the same conditions in numeric form, so they bucket the same
// way: only thunderstorms are stormy, anything else with cloud or precipitation
// is cloudy, and a clear sky is sunny.
inline bool isStormy(int code) { return code >= 95; }

inline bool isSnowy(int code) {
  return (code >= 71 && code <= 77) || code == 85 || code == 86;
}

inline bool isClear(int code) { return code == 0; }

// Short enough to leave room for the glyphs on a 16-column panel.
inline String describe(int code) {
  switch (code) {
    case 0:  return "Clear";
    case 1:  return "Mostly Clear";
    // Twelve columns is all an overcast draw set leaves on a 16-column panel,
    // so this one uses the conventional forecast abbreviation rather than being
    // truncated to "Partly Cl...".
    case 2:  return "Partly Cldy";
    case 3:  return "Overcast";
    case 45: return "Fog";
    case 48: return "Rime Fog";
    case 51:
    case 53:
    case 55: return "Drizzle";
    case 56:
    case 57: return "Icy Drizzle";
    case 61: return "Light Rain";
    case 63: return "Rain";
    case 65: return "Heavy Rain";
    case 66:
    case 67: return "Icy Rain";
    case 71: return "Light Snow";
    case 73: return "Snow";
    case 75: return "Heavy Snow";
    case 77: return "Snow Grains";
    case 80:
    case 81: return "Rain Showers";
    case 82: return "Downpour";
    case 85:
    case 86: return "Snow Showers";
    case 95: return "Thunderstorm";
    case 96:
    case 99: return "Storm + Hail";
    default: return "Forecast";
  }
}

}  // namespace weather_detail

// A decoded forecast, reduced to what the display needs: two rows of text and
// the glyph names to draw beside them.
struct Forecast {
  bool ok = false;
  String tone;           // hot, medium, cold
  String precipitation;  // sunny, cloudy, stormy
  String dayOrNight;     // day, night
  String line1;          // condition, e.g. "Partly Cloudy"
  String line2;          // temperature and tone, e.g. "84F Mild"
  String glyphs[kMaxGlyphs];
  uint8_t glyphCount = 0;
};

// Return the bitmap for a draw-set name, or nullptr when the name is unknown.
// An unknown name is drawn as nothing rather than failing, so a draw set the
// firmware has not caught up with still renders the glyphs it does know.
inline const uint8_t* glyphBitmap(const String& name) {
  if (name == "sun") return weather_detail::kSun;
  if (name == "moon") return weather_detail::kMoon;
  if (name == "cloud") return weather_detail::kCloud;
  if (name == "rain") return weather_detail::kRain;
  if (name == "snow") return weather_detail::kSnow;
  return nullptr;
}

// Human-readable form of a temperature bucket, for the second row.
inline String toneLabel(const String& tone) {
  if (tone == "hot") return "Hot";
  if (tone == "cold") return "Cold";
  return "Mild";
}

// Build the draw set for the current conditions, in draw order: the sky body
// first, then the overcast overlay when there is one. Mirrors the set the
// weather server asks for, so both agree on what is on screen.
inline void buildGlyphs(Forecast& forecast) {
  forecast.glyphCount = 0;
  forecast.glyphs[forecast.glyphCount++] =
      forecast.dayOrNight == "day" ? "sun" : "moon";

  if (forecast.precipitation == "sunny") {
    return;
  }
  forecast.glyphs[forecast.glyphCount++] = "cloud";
  forecast.glyphs[forecast.glyphCount++] =
      forecast.tone == "cold" ? "snow" : "rain";
}

// Decode a forecast payload. Returns false when the body is not a forecast this
// firmware understands, which is how a plain text data.url keeps working
// unchanged. `forecast` is reset either way, so a failed parse can never leave
// the previous reading's glyphs on screen.
inline bool parse(const String& body, Forecast& forecast) {
  forecast = Forecast();

  // A forecast is JSON. Anything else is somebody's text file, so skip the
  // parse entirely rather than paying for it on every fetch.
  if (body.length() == 0 || body[0] != '{') {
    return false;
  }

  // Only the current-conditions block is needed, so the filter keeps the
  // document small no matter how much the endpoint returns.
  JsonDocument filter;
  filter["current"]["temperature_2m"] = true;
  filter["current"]["weather_code"] = true;
  filter["current"]["is_day"] = true;

  JsonDocument doc;
  const DeserializationError error =
      deserializeJson(doc, body, DeserializationOption::Filter(filter));
  if (error) {
    return false;
  }

  JsonObjectConst current = doc["current"];
  if (current.isNull() || current["temperature_2m"].isNull() ||
      current["weather_code"].isNull()) {
    return false;
  }

  const float degrees = current["temperature_2m"].as<float>();
  const int code = current["weather_code"].as<int>();
  // is_day is optional: without it, assume day so the panel still shows a sky.
  const bool isDay = current["is_day"] | 1;

  if (degrees >= weather_detail::kHotThresholdF) {
    forecast.tone = "hot";
  } else if (degrees < weather_detail::kColdThresholdF) {
    forecast.tone = "cold";
  } else {
    forecast.tone = "medium";
  }

  if (weather_detail::isStormy(code)) {
    forecast.precipitation = "stormy";
  } else if (weather_detail::isClear(code)) {
    forecast.precipitation = "sunny";
  } else {
    forecast.precipitation = "cloudy";
  }

  // Snow reports the cold glyph even when the air is above the cold threshold,
  // because the drawn overlay has to match what is actually falling.
  if (weather_detail::isSnowy(code)) {
    forecast.tone = "cold";
  }

  forecast.dayOrNight = isDay ? "day" : "night";
  forecast.line1 = weather_detail::describe(code);
  forecast.line2 = String(static_cast<int>(lroundf(degrees))) + "F " +
                   toneLabel(forecast.tone);
  // Storms are flagged in text as well as in the glyphs, so the severity still
  // reads on a panel with the glyph column turned off.
  if (forecast.precipitation == "stormy") {
    forecast.line2 = "! " + forecast.line2;
  }

  buildGlyphs(forecast);
  forecast.ok = true;
  return true;
}

}  // namespace weather
