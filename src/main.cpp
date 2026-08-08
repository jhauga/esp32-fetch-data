// esp32-fetch-data
// Fetch a data file over WiFi and print it to a configurable display.
//
// Behavior is driven by config.json (LittleFS) with safe built-in defaults:
//   1. Low power     - the display is dark while idle and the device can power
//                      down between fetches (deep/light sleep) to extend battery
//                      life. A button press (or other configured action) brings
//                      it back, acting like the power source was switched on.
//   2. Offline cache - the last good reading is stored in NVS. When a fetch
//                      fails, that cached value is shown instead of an error.
//   3. Configuration - displays, timing, the trigger action, and the shutdown
//                      method are all set in config.json.
//   4. Action-gated  - button/sensor triggers never fetch on their own. A cold
//                      power-on idles (display off) and waits; the fetch runs
//                      only when the action fires (e.g. the button is pressed).
//   5. Display off   - the display lights up only to show a fetch result. After
//                      display.displayTimeMs it turns off and shows nothing
//                      until the next action.
///////////////////////////////////////////////////////////////////////////////

#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>

#include "Arduino_ota.h"
#include "Config.h"
#include "Display.h"
#include "Power.h"
#include "Storage.h"
#include "Weather.h"

namespace {

AppConfig g_config;
DisplayDriver* g_display = nullptr;

// The most recent payload decoded as a forecast, when it was one. Held at file
// scope so showScreen can style from it the same way the other cases style from
// their arguments. Reset on every parse attempt, so a plain text payload can
// never leave the previous forecast on screen.
weather::Forecast g_forecast;

// Result of a fetch attempt: either fresh data or a reason it failed.
struct FetchResult {
  bool ok = false;
  String value;
};

String progressDots(uint8_t count) {
  String dots;
  for (uint8_t i = 0; i < count; ++i) {
    dots += '.';
  }
  return dots;
}

// Strip leading markdown hashes and surrounding whitespace from the payload.
String sanitizeData(const String& rawData) {
  String cleaned = rawData;
  if (!g_config.preserveNewlines) {
    cleaned.replace("\r", " ");
    cleaned.replace("\n", " ");
  }
  cleaned.trim();

  while (cleaned.startsWith("#")) {
    cleaned.remove(0, 1);
    cleaned.trim();
  }

  return cleaned.length() > 0 ? cleaned : "<no data>";
}

// Columns the forecast glyph set claims on the top row: one per glyph, plus a
// space so the artwork never touches the label. Zero when the glyphs are turned
// off, the panel cannot draw them, or the payload was not a forecast.
uint8_t glyphColumns() {
  if (!g_config.showWeatherGlyph || g_display == nullptr ||
      !g_display->supportsGlyphs() || g_forecast.glyphCount == 0) {
    return 0;
  }
  return g_forecast.glyphCount + 1;
}

// Draw the decoded forecast's glyph set at the right end of the top row. The
// set and its names come from Weather.h, so the panel draws the same set the
// weather server asks for. Call after showLines, which blanks the row and
// leaves these columns free (see glyphColumns).
void drawForecastGlyphs() {
  if (glyphColumns() == 0) {
    return;
  }

  const uint8_t* bitmaps[weather::kMaxGlyphs];
  for (uint8_t i = 0; i < g_forecast.glyphCount; ++i) {
    bitmaps[i] = weather::glyphBitmap(g_forecast.glyphs[i]);
  }
  g_display->showGlyphs(bitmaps, g_forecast.glyphCount, 0,
                        g_display->columns() - g_forecast.glyphCount);
}

// Print to screen, using switch statement to determine all outputs. Having
// all outputdata in switch statments makes them available to edit in one
// place instead of editing different lines to change screen data.
// screenOutput: Case to use for data to output for screen
// count: Used only in case 0 for loading progress indicator
// rawData: The fetched or data from memory
void showScreen(int screenOutput,
                uint8_t count = 0,
                const String& rawData = "") {
  // Cases 0-2 are pre-fetch progress screens (connecting/fetching). They are
  // feedback only, so display.showFetchProgress = false suppresses them: the
  // display stays dark through the whole connect + fetch and the backlight is
  // lit only for the result window, which is a large share of the awake-time
  // draw on battery. Result and error screens (3-5) always show.
  if (screenOutput <= 2 && !g_config.showFetchProgress) {
    return;
  }
  // declare the string line variables, and define in switch
  String line1;
  String line2;
  switch (screenOutput) {
    case 0: {
      line1 = "Connecting WiFi";
      line2 = progressDots(count);
      break;
    }
    case 1: {
      line1 = "WiFi connected";
      line2 = "Fetching data";
      break;
    }
    case 2: {
      line1 = "Fetching Data";
      line2 = "Loading...";
      break;
    }
    case 3: {
      line1 = "Current Data:";
      line2 = rawData;
      break;
    }
    case 4: {
      line1 = "Connection Error";
      line2 = "Last fetched value";
      break;
    }
    case 5: {
      line1 = "Fetch memory:";
      line2 = rawData;
      break;
    }
    case 6: {
      // A decoded forecast: the condition reads on the top row and the
      // temperature with its tone on the bottom, so the whole reading fits two
      // rows with no label spent on saying it is data. Used for both a fresh
      // and a cached forecast -- the connection-error notice (case 4) is what
      // marks the cached one as stale.
      const uint8_t width = g_display ? g_display->columns() : DISPLAY_COLS_DEFAULT;
      const uint8_t reserved = glyphColumns();
      // Trim the label to what the glyphs leave, so the two never collide.
      line1 = display_detail::fitLine(
          g_forecast.line1, reserved < width ? width - reserved : width,
          g_config.preserveNewlines);
      line2 = g_forecast.line2;
      break;
    }
  }
  // output line 1 and line 2 value accordingly
  if (g_display) {
    g_display->showLines(line1, line2);
    if (screenOutput == 6) {
      drawForecastGlyphs();
    }
  }
}

// Turn the display fully off (clear + backlight off) so it draws no light and
// shows nothing. This is the idle state: dark until the next action.
void displayOff() {
  if (g_display) {
    g_display->powerOff();
  }
}

// Fully powers down the radio. ensureWifi brings it back on demand, so this is
// safe to call whenever the connection is no longer needed. Left alone, an idle
// STA link -- or a failed connect endlessly retrying in the background -- keeps
// the modem drawing tens of mA, which is what empties a battery pack.
void wifiOff() {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}

// Connects to WiFi, surfacing progress on the display. Returns false on timeout.
bool ensureWifi() {
  if (WiFi.status() == WL_CONNECTED) {
    return true;
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(g_config.wifiSsid.c_str(), g_config.wifiPassword.c_str());

  const unsigned long startedAt = millis();
  uint8_t dotCount = 0;

  while (WiFi.status() != WL_CONNECTED) {
    showScreen(0, dotCount);
    delay(250);
    dotCount = (dotCount + 1) % 4;

    if (millis() - startedAt > 20000UL) {
      Serial.println("WiFi connect timed out.");
      return false;
    }
  }

  Serial.print("Connected. IP: ");
  Serial.println(WiFi.localIP());
  showScreen(1);
  if (g_config.showFetchProgress) {
    delay(500);  // hold the notice long enough to read; pointless when hidden
  }
  return true;
}

// Performs the HTTP GET and returns the sanitized body, or a failure result.
FetchResult fetchData() {
  FetchResult result;

  if (WiFi.status() != WL_CONNECTED) {
    return result;  // ok == false
  }

  HTTPClient http;
  http.useHTTP10(true);
  http.setTimeout(g_config.httpTimeoutMs);

  if (!http.begin(g_config.dataUrl)) {
    Serial.println("HTTP begin failed.");
    return result;
  }

  const int httpCode = http.GET();

  // Only a 2xx response carries real data. A negative code is a transport
  // error; a 4xx/5xx (e.g. 404) returns an error page we must NOT display as
  // data -- treat both as a failed fetch so the cached value is shown instead.
  if (httpCode < 200 || httpCode >= 300) {
    if (httpCode > 0) {
      Serial.printf("HTTP GET failed: status %d\n", httpCode);
    } else {
      Serial.print("HTTP GET failed: ");
      Serial.println(http.errorToString(httpCode));
    }
    http.end();
    return result;
  }

  result.value = sanitizeData(http.getString());
  result.ok = true;
  http.end();
  return result;
}

// One full cycle: connect, fetch, display. On failure, fall back to the last
// cached reading with a brief connection-error notice (goal 2).
void runFetchCycle() {
  showScreen(2);

  FetchResult result;
  if (ensureWifi()) {
    result = fetchData();
  }

  if (result.ok) {
    storage::saveLastData(result.value);
    Serial.print("Fetched data: ");
    Serial.println(result.value);
    // A forecast payload gets the styled two-row reading; anything else falls
    // through to the plain value screen, so a text data.url is unaffected.
    showScreen(weather::parse(result.value, g_forecast) ? 6 : 3, 0,
               result.value);
    return;
  }

  // Connection/fetch failure -> show notice, then the cached value.
  Serial.println("Fetch failed; using stored value.");
  showScreen(4);
  delay(g_config.connectionErrorMs);

  String cached = storage::loadLastData();
  if (cached.isEmpty()) {
    cached = "<none>";
  }
  // The cache holds the raw payload, so a stored forecast is shown as one
  // rather than as a screenful of JSON.
  showScreen(weather::parse(cached, g_forecast) ? 6 : 5, 0, cached);
}

// An action fired: fetch and show the result, hold it on screen for the
// configured window, then turn the display off so it idles dark again.
//
// In the sleep modes this is also where the battery-friendly OTA opportunity
// runs: WiFi is still up from the fetch, so the device offers an update (a brief
// listen window or a proxy pull) before powering down, then sleeps as usual.
// When OTA is not built in, ota::run is a no-op and the cycle is unchanged.
void runActionCycle() {
  runFetchCycle();

  bool otaHeldDisplay = false;
  if (g_config.shutdownMethod != ShutdownMethod::None) {
    otaHeldDisplay = ota::run(g_config);
  }
  if (!otaHeldDisplay) {
    delay(g_config.displayTimeMs);
  }

  displayOff();
}

// True when the configured trigger waits on a GPIO (button/sensor). Timer/None
// wake on the RTC timer and need no pin.
bool actionUsesWakePin() {
  return g_config.actionType == ActionType::Button ||
         g_config.actionType == ActionType::Sensor;
}

// The GPIO the active trigger waits on (button or sensor pin).
int actionWakePin() {
  return g_config.actionType == ActionType::Sensor ? g_config.sensorPin
                                                   : g_config.buttonPin;
}

// Level on the wake pin that counts as "fired", for light-sleep GPIO wake. The
// sensor is treated as active-high; the button follows its configured polarity.
gpio_int_type_t actionWakeLevel() {
  if (g_config.actionType == ActionType::Sensor) {
    return GPIO_INTR_HIGH_LEVEL;
  }
  return g_config.buttonActiveLow ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL;
}

// Sensor dwell filter: a sensor hit counts only after the pin stays active
// (high) for sensorHoldMs, so a noise blip -- or a spurious wake from sleep --
// does not trigger a full fetch cycle. Always true for non-sensor actions.
bool sensorHoldSatisfied() {
  if (g_config.actionType != ActionType::Sensor) {
    return true;
  }
  const unsigned long startedAt = millis();
  while (millis() - startedAt < g_config.sensorHoldMs) {
    if (digitalRead(g_config.sensorPin) != HIGH) {
      return false;
    }
    delay(10);
  }
  return true;
}

// Hibernation: deep sleep with every RTC power domain the configured wake
// source does not need forced off, dropping the chip-level sleep current from
// roughly 10 uA (plain deep sleep) to roughly 5 uA. Nothing this firmware
// keeps across a sleep lives in RTC memory (the cached reading and WiFi
// credentials are in NVS flash), so the RTC memory banks and oscillators can
// always go. The RTC peripherals domain is the one exception: the ext0 wake
// source and the RTC pull holding the wake pin at a defined level both live
// there, so a button/sensor trigger keeps it powered - turning it off would
// leave the device unable to wake on a press (or waking constantly on a
// floating pin). Timer wake runs from the RTC slow clock and needs none of it.
void applyHibernatePowerDomains() {
  esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_SLOW_MEM, ESP_PD_OPTION_OFF);
  esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_FAST_MEM, ESP_PD_OPTION_OFF);
  esp_sleep_pd_config(ESP_PD_DOMAIN_XTAL, ESP_PD_OPTION_OFF);
  esp_sleep_pd_config(ESP_PD_DOMAIN_RTC8M, ESP_PD_OPTION_OFF);

  if (actionUsesWakePin()) {
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    Serial.println(
        "Hibernate: RTC peripherals stay on so the wake pin works; all other "
        "RTC domains off.");
  } else {
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_OFF);
    Serial.println("Hibernate: all RTC domains off (timer wake only).");
  }
}

// Configures the wake source for the configured action and enters deep sleep.
// The display is turned off first so the device sleeps showing nothing. The
// hibernate method rides this same path and additionally powers down the RTC
// domains the wake source does not need (see applyHibernatePowerDomains).
//
// Deep sleep can only wake from a GPIO via ext0, which is limited to RTC-capable
// pins. The caller guarantees the wake pin is RTC-capable before selecting deep
// sleep (see resolveShutdownMethod); a non-RTC pin is routed to light sleep
// instead, which can wake from any GPIO.
void enterDeepSleep() {
  displayOff();
  wifiOff();  // stop the radio cleanly before powering down

  switch (g_config.actionType) {
    case ActionType::Button: {
      const int level = g_config.buttonActiveLow ? 0 : 1;
      if (g_config.buttonActiveLow) {
        rtc_gpio_pullup_en(static_cast<gpio_num_t>(g_config.buttonPin));
        rtc_gpio_pulldown_dis(static_cast<gpio_num_t>(g_config.buttonPin));
      } else {
        rtc_gpio_pulldown_en(static_cast<gpio_num_t>(g_config.buttonPin));
        rtc_gpio_pullup_dis(static_cast<gpio_num_t>(g_config.buttonPin));
      }
      esp_sleep_enable_ext0_wakeup(
          static_cast<gpio_num_t>(g_config.buttonPin), level);
      Serial.printf("Deep sleep: wake on button (GPIO %d).\n",
                    g_config.buttonPin);
      break;
    }
    case ActionType::Sensor: {
      // The sensor is active-high, so hold the pin low while asleep. Without a
      // pull the pin floats once the digital GPIO block powers down, and noise
      // on a floating ext0 pin wakes the device repeatedly, draining the
      // battery it was sleeping to protect.
      rtc_gpio_pulldown_en(static_cast<gpio_num_t>(g_config.sensorPin));
      rtc_gpio_pullup_dis(static_cast<gpio_num_t>(g_config.sensorPin));
      esp_sleep_enable_ext0_wakeup(
          static_cast<gpio_num_t>(g_config.sensorPin), 1);
      Serial.printf("Deep sleep: wake on sensor (GPIO %d).\n",
                    g_config.sensorPin);
      break;
    }
    case ActionType::Timer: {
      esp_sleep_enable_timer_wakeup(
          static_cast<uint64_t>(g_config.timerIntervalMs) * 1000ULL);
      Serial.printf("Deep sleep: wake on timer (%lu ms).\n",
                    g_config.timerIntervalMs);
      break;
    }
    case ActionType::None: {
      esp_sleep_enable_timer_wakeup(
          static_cast<uint64_t>(g_config.timerIntervalMs) * 1000ULL);
      break;
    }
  }

  if (g_config.shutdownMethod == ShutdownMethod::Hibernate) {
    applyHibernatePowerDomains();
  }

  Serial.flush();
  esp_deep_sleep_start();
}

// "Always on" loop used when shutdown method is "none": the MCU stays awake but
// the display is kept dark, lighting up only to show a fetch. Poll the button
// (and refresh on the timer interval), then blank the display once its window
// elapses.
void runPollingLoop() {
  static int lastButtonState = HIGH;
  static int lastSensorState = LOW;
  static unsigned long lastRefreshAt = 0;
  static bool displayActive = false;
  static unsigned long shownAt = 0;

  if (g_config.actionType == ActionType::Sensor) {
    const int currentSensorState = digitalRead(g_config.sensorPin);
    // Rising edge starts the dwell check; the hold filter rejects blips.
    if (lastSensorState == LOW && currentSensorState == HIGH &&
        sensorHoldSatisfied()) {
      runFetchCycle();
      if (!ota::enabled()) {
        wifiOff();
      }
      displayActive = true;
      shownAt = millis();
      // Require the sensor to release before it can trigger again, mirroring
      // the button's edge detection.
      lastSensorState = HIGH;
    } else {
      lastSensorState = currentSensorState;
    }
  }

  if (g_config.actionType == ActionType::Button) {
    const int currentButtonState = digitalRead(g_config.buttonPin);
    const int pressedState = g_config.buttonActiveLow ? LOW : HIGH;
    const int releasedState = g_config.buttonActiveLow ? HIGH : LOW;

    if (lastButtonState == releasedState && currentButtonState == pressedState) {
      runFetchCycle();
      // Idle with the radio off; the next press reconnects. OTA builds keep it
      // up because the always-on listener needs the link.
      if (!ota::enabled()) {
        wifiOff();
      }
      displayActive = true;
      shownAt = millis();
    }
    lastButtonState = currentButtonState;
  }

  if (g_config.actionType == ActionType::Timer &&
      millis() - lastRefreshAt >= g_config.timerIntervalMs) {
    lastRefreshAt = millis();
    runFetchCycle();
    if (!ota::enabled()) {
      wifiOff();
    }
    displayActive = true;
    shownAt = millis();
  }

  // Once the display window elapses, turn the display off and leave it dark
  // until the next action.
  if (displayActive && millis() - shownAt >= g_config.displayTimeMs) {
    displayOff();
    displayActive = false;
  }

  delay(20);
}

// Returns the shutdown method the device can actually honor with the configured
// trigger pin. Deep sleep wakes from a button/sensor only through ext0, which is
// limited to RTC-capable GPIOs; if the configured pin is not RTC-capable, deep
// sleep would never wake on a press. In that case we transparently fall back to
// light sleep, which can wake from any GPIO -- so any valid pin keeps working
// (just without the deepest power state). RTC pins and timer/none triggers are
// returned unchanged.
ShutdownMethod resolveShutdownMethod() {
  const bool wantsDeepSleep =
      g_config.shutdownMethod == ShutdownMethod::DeepSleep ||
      g_config.shutdownMethod == ShutdownMethod::Hibernate;
  if (wantsDeepSleep && actionUsesWakePin() &&
      !rtc_gpio_is_valid_gpio(static_cast<gpio_num_t>(actionWakePin()))) {
    Serial.printf(
        "GPIO %d is not RTC-capable, so deep sleep cannot wake on it; "
        "using light sleep instead (wakes from any GPIO).\n",
        actionWakePin());
    return ShutdownMethod::LightSleep;
  }
  return g_config.shutdownMethod;
}

// Human-readable name of a shutdown method, for the boot log.
const char* shutdownMethodName(ShutdownMethod method) {
  switch (method) {
    case ShutdownMethod::DeepSleep:
      return "deepSleep";
    case ShutdownMethod::Hibernate:
      return "hibernate";
    case ShutdownMethod::LightSleep:
      return "lightSleep";
    case ShutdownMethod::None:
      return "none (always on)";
  }
  return "unknown";
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(50);

  const bool configLoaded = loadConfig(g_config);

  // WiFi credential provisioning. The first USB flash ships a config.json with
  // the real network credentials, which are saved to NVS here. Later (OTA)
  // firmware can then leave config.json's credentials empty -- the image and any
  // redistributed config carry no secrets -- and the device falls back to the
  // credentials stored on-device. NVS survives OTA, which only rewrites the app
  // partition. See storage::saveWifiCredentials for the no-empty/no-churn rules.
  if (!g_config.wifiSsid.isEmpty()) {
    storage::saveWifiCredentials(g_config.wifiSsid, g_config.wifiPassword);
  } else {
    g_config.wifiSsid = storage::loadWifiSsid();
    g_config.wifiPassword = storage::loadWifiPassword();
    if (!g_config.wifiSsid.isEmpty()) {
      Serial.println("Using WiFi credentials provisioned in NVS.");
    }
  }

  g_display = createDisplay(g_config);
  g_display->begin();
  if (!g_config.showFetchProgress) {
    // begin() lights the backlight. With the progress screens hidden, keep the
    // display dark from the very start of the cycle; showing a result turns it
    // back on. Otherwise the backlight would burn over a blank screen for the
    // whole connect + fetch on every wake.
    displayOff();
  }

  // Configure the trigger pin for polling/level reads.
  if (g_config.actionType == ActionType::Button) {
    pinMode(g_config.buttonPin,
            g_config.buttonActiveLow ? INPUT_PULLUP : INPUT_PULLDOWN);
  } else if (g_config.actionType == ActionType::Sensor) {
    pinMode(g_config.sensorPin, INPUT);
  }

  // Low-power baseline (independent of the sleep strategy below): stop the
  // unused Bluetooth/ADC blocks and pull every GPIO the active configuration
  // does not drive to a defined level so no unused pin floats. Runs after the
  // display and trigger pins are claimed so those are skipped.
  power::begin(g_config);

  // Pick the shutdown method the configured trigger pin can actually support, so
  // a non-RTC button/sensor pin still wakes the device (via light sleep) instead
  // of sleeping forever. Everything below reads g_config.shutdownMethod.
  g_config.shutdownMethod = resolveShutdownMethod();
  Serial.printf("Power: shutdown method '%s'.\n",
                shutdownMethodName(g_config.shutdownMethod));

  if (g_config.shutdownMethod == ShutdownMethod::None) {
    // The always-on loop spends nearly all its time idle, so run the core at
    // 80 MHz (the lowest clock the WiFi stack supports) to roughly halve the
    // awake current. The sleep modes keep the default clock so a fetch
    // finishes fast and the device gets back to sleep sooner.
    setCpuFrequencyMhz(80);
    if (!configLoaded) {
      // The most expensive way to run on battery is by accident: without
      // config.json on LittleFS the firmware silently falls back to this
      // always-on mode and a 4xAA pack drains in about a day.
      Serial.println(
          "WARNING: no config.json loaded; power management fell back to the "
          "always-on default. On battery, upload the filesystem "
          "(pio run -t uploadfs) so power.shutdown.method takes effect.");
    }
  }

  const esp_sleep_wakeup_cause_t wakeCause = esp_sleep_get_wakeup_cause();
  Serial.printf("Boot (wake cause: %d).\n", static_cast<int>(wakeCause));

  // Button and sensor are user-initiated triggers: the program runs only when
  // that action fires, never on its own. On a cold power-on there is no wake
  // source, so we idle (display off) and wait for the action instead of
  // fetching. A wake caused by the action -- or a timer/none trigger -- fetches.
  const bool wokeFromAction = wakeCause == ESP_SLEEP_WAKEUP_EXT0 ||
                              wakeCause == ESP_SLEEP_WAKEUP_EXT1 ||
                              wakeCause == ESP_SLEEP_WAKEUP_TIMER;
  const bool actionIsUserTriggered =
      g_config.actionType == ActionType::Button ||
      g_config.actionType == ActionType::Sensor;
  // A sensor wake must also pass the dwell filter (sensorHoldMs), so a noise
  // blip that woke the device goes straight back to sleep instead of fetching.
  const bool shouldFetch = (!actionIsUserTriggered || wokeFromAction) &&
                           (!wokeFromAction || sensorHoldSatisfied());

  if (shouldFetch) {
    runActionCycle();  // fetch, hold for the window, then turn the display off
  } else {
    Serial.println("Idle: waiting for action to fetch.");
    displayOff();  // nothing shown until an action occurs
  }

  if (g_config.shutdownMethod == ShutdownMethod::DeepSleep ||
      g_config.shutdownMethod == ShutdownMethod::Hibernate) {
    enterDeepSleep();  // does not return
  }
  // ShutdownMethod::None / LightSleep fall through to loop().

  // Always-on (`none`) mode keeps a continuous OTA listener so updates are
  // available any time, not just in the post-fetch window. The sleep modes use
  // that window instead (handled in runActionCycle) and skip this. OTA needs an
  // active WiFi link, so connect first, then idle dark while it listens.
  if (ota::enabled() && g_config.shutdownMethod == ShutdownMethod::None &&
      ensureWifi()) {
    ota::begin(g_config);
    displayOff();
  }
}

void loop() {
  ota::handle();  // services OTA when enabled; an inline no-op otherwise

  if (g_config.shutdownMethod == ShutdownMethod::None) {
    ota::poll(g_config);  // periodic auto-refresh on steady power (periodic mode)
    runPollingLoop();
    return;
  }

  // LightSleep: stay dark and napping until the action fires, then fetch, show
  // the result for the configured window, blank the display, and nap again.
  if (g_config.shutdownMethod == ShutdownMethod::LightSleep) {
    if (g_config.actionType == ActionType::Timer ||
        g_config.actionType == ActionType::None) {
      esp_sleep_enable_timer_wakeup(
          static_cast<uint64_t>(g_config.timerIntervalMs) * 1000ULL);
    } else {
      // Light sleep can wake from a GPIO level on any digital pin (not just the
      // RTC-capable ones ext0 requires), so the button/sensor works on whatever
      // valid pin config.json names.
      const int wakePin = actionWakePin();
      gpio_wakeup_enable(static_cast<gpio_num_t>(wakePin), actionWakeLevel());
      esp_sleep_enable_gpio_wakeup();
    }

    displayOff();  // dark while sleeping
    // The connection does not survive the nap anyway, so power the radio off
    // rather than letting it retry through the sleep; the wake-up fetch
    // reconnects. OTA builds skip this: the listener's socket must survive.
    if (!ota::enabled()) {
      wifiOff();
    }
    Serial.flush();  // drain the UART before the clocks gate off
    esp_light_sleep_start();
    // Woke from the action: fetch, hold, then blank again. A sensor wake must
    // first pass the dwell filter; a blip re-enters sleep on the next loop.
    if (sensorHoldSatisfied()) {
      runActionCycle();
    }
  }
}
