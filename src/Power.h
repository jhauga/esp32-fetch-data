// Power.h
// Low-power baseline for esp32-fetch-data.
//
// The sleep/clock strategy lives in main.cpp (WiFi off between fetches, reduced
// CPU clock in always-on mode, deep/light sleep). This module handles the two
// remaining leaks that are independent of the run mode:
//
//   1. Unused on-chip peripherals. This is a WiFi-only firmware, so the
//      Bluetooth controller is dead weight; and it never calls analogRead(), so
//      the SAR ADC power domain should not be held on. See
//      disableUnusedPeripherals().
//
//   2. Floating GPIOs. Every pin the active configuration does not drive is left
//      as a high-impedance input by default. A floating input picks up noise,
//      which both radiates EMI and burns current in the input buffer as it
//      toggles around the logic threshold. Tying each unused pin to a defined
//      level with an internal pulldown removes both. See configureUnusedPins().
//
// A note on the I2C/SPI/UART buses: this firmware only ever starts a bus it
// actually uses -- Wire.begin() runs inside the I2C display driver, SPI.begin()
// inside the SPI display drivers, and Serial carries the logs the whole time.
// A bus that is not used is therefore never initialized in the first place, so
// there is nothing to end() or deinit(); ending Serial or the active display bus
// would just break a working device. The "turn off unused buses" goal is met by
// never bringing them up, not by tearing them down here.
#pragma once

#include <Arduino.h>

#include "Config.h"

namespace power {

namespace power_detail {

// ESP32 hardware SPI (VSPI) default wiring. The SPI display drivers in Display.h
// ride these fixed pins; only the control lines (CS/DC/RST) are configurable.
constexpr int kSpiSck = 18;
constexpr int kSpiMosi = 23;
constexpr int kSpiMiso = 19;

// GPIOs this module is allowed to reconfigure as unused inputs. Deliberately
// excludes:
//   - 6-11  : wired to the SPI flash. Touching them bricks the running image.
//   - 1, 3  : UART0 TX/RX, used continuously by the serial log.
//   - 0,2,5,12,15 : boot strapping pins. They have board pull networks and set
//                   flash voltage / boot mode; leave them to the board so a
//                   reset still straps correctly.
//   - 34-39 : input-only. They have no internal pulldown to apply, so they are
//             reported (see the dump) but skipped -- a floating input-only pin
//             needs an external resistor.
constexpr uint8_t kManageablePins[] = {4,  13, 14, 16, 17, 18, 19, 21,
                                       22, 23, 25, 26, 27, 32, 33};

// OR a valid GPIO number (0-39) into a pin bitmask; ignore anything out of range
// (a config may leave an optional pin unset/negative).
inline void addPin(uint64_t& mask, int pin) {
  if (pin >= 0 && pin <= 39) {
    mask |= (1ULL << pin);
  }
}

// True when the display type drives the shared I2C bus (SDA/SCL).
inline bool displayUsesI2c(const String& type) {
  return type == "lcd_i2c" || type == "oled_ssd1306" || type == "oled_sh1107";
}

// True when the display type drives the hardware SPI bus.
inline bool displayUsesSpi(const String& type) {
  return type == "tft_ili9341" || type == "tft_ili9341_touch" ||
         type == "matrix_max7219";
}

}  // namespace power_detail

// Builds the set of GPIOs the active configuration actually drives, so the
// unused-pin pass leaves them alone. Pins are reserved from the configured
// values (not the compiled-in driver), which is intentional: reserving a pin a
// disabled driver would have used is harmless, while pulling one low that the
// hardware needs is not.
inline uint64_t buildUsedPinMask(const AppConfig& cfg) {
  using namespace power_detail;
  uint64_t used = 0;

  // Trigger pin for the active action.
  if (cfg.actionType == ActionType::Button) {
    addPin(used, cfg.buttonPin);
  } else if (cfg.actionType == ActionType::Sensor) {
    addPin(used, cfg.sensorPin);
  }

  // Display wiring, by driver family.
  String type = cfg.displayType;
  type.toLowerCase();
  if (displayUsesI2c(type)) {
    addPin(used, cfg.i2cSda);
    addPin(used, cfg.i2cScl);
  } else if (type == "lcd") {  // parallel LiquidCrystal
    addPin(used, cfg.lcdRsPin);
    addPin(used, cfg.lcdEnPin);
    addPin(used, cfg.lcdD4Pin);
    addPin(used, cfg.lcdD5Pin);
    addPin(used, cfg.lcdD6Pin);
    addPin(used, cfg.lcdD7Pin);
  } else if (displayUsesSpi(type)) {
    addPin(used, kSpiSck);
    addPin(used, kSpiMosi);
    addPin(used, kSpiMiso);
    addPin(used, cfg.spiCsPin);
    if (type != "matrix_max7219") {  // MAX7219 has no DC/RST lines
      addPin(used, cfg.spiDcPin);
      addPin(used, cfg.spiRstPin);
    }
  }

  return used;
}

// Powers down the on-chip blocks this firmware never uses. Call once at boot,
// before WiFi is started.
inline void disableUnusedPeripherals() {
  // Bluetooth: this is a WiFi-only design. The BT controller draws power once
  // its clock/RF is up, so release it. btStop() is a no-op if it was never
  // started, so this is always safe.
  if (btStop()) {
    Serial.println("Power: Bluetooth controller stopped (unused).");
  }

  // ADC: nothing to do, and doing something here is actively wrong. The SAR ADC
  // power domain is reference-counted (adc_power_acquire/adc_power_release).
  // This firmware performs no analogRead(), so it never acquires the domain and
  // the domain is already unpowered -- the requested "power off the unused ADC"
  // is satisfied by construction. Calling adc_power_off() (the deprecated
  // force-off) issues an unbalanced release against a zero count, which the core
  // asserts on and aborts ("s_sar_power_on_cnt == 0"). WiFi acquires/releases
  // ADC2 itself for RF calibration, so leaving the domain to its owners is both
  // correct and lowest-power.
  Serial.println("Power: SAR ADC left unpowered (no analog reads).");
}

// Verification aid: reports, for every managed GPIO, whether the configuration
// claims it and what state this pass left it in. Stands in for the IDF 5.x
// gpio_dump_io_configuration(), which this core (Arduino 2.0.17 / IDF 4.4) does
// not provide -- same intent, limited to what this toolchain can read back.
inline void dumpPinConfiguration(uint64_t usedMask, uint64_t pulledMask) {
  Serial.println("============ Unused-Pin Config ============");
  for (uint8_t pin : power_detail::kManageablePins) {
    const bool used = usedMask & (1ULL << pin);
    const bool pulled = pulledMask & (1ULL << pin);
    Serial.printf("IO[%2u] %-6s -> %s\n", pin, used ? "USED" : "UNUSED",
                  used     ? "left as configured"
                  : pulled ? "INPUT_PULLDOWN"
                           : "unchanged");
  }
  Serial.println("Note: input-only GPIOs 34-39 have no internal pulldown and");
  Serial.println("      are left to external resistors (not managed here).");
  Serial.println("===========================================");
}

// Ties every GPIO the configuration does not drive to a defined level with an
// internal pulldown, so no unused pin is left floating. Must run after the
// display and trigger pins are configured so their pins are already claimed;
// the used-pin mask guarantees those are skipped regardless of call order.
// Set `verbose` to log the resulting per-pin map.
inline void configureUnusedPins(const AppConfig& cfg, bool verbose = false) {
  const uint64_t used = buildUsedPinMask(cfg);
  uint64_t pulled = 0;
  uint8_t count = 0;

  for (uint8_t pin : power_detail::kManageablePins) {
    if (used & (1ULL << pin)) {
      continue;  // driven by the active configuration
    }
    // Pull unused pins low so a pin with nothing attached sits at a defined
    // level instead of floating (prevents EMI and input-buffer leakage).
    pinMode(pin, INPUT_PULLDOWN);
    pulled |= (1ULL << pin);
    ++count;
  }

  Serial.printf("Power: %u unused GPIO(s) set to INPUT_PULLDOWN.\n", count);
  if (verbose) {
    dumpPinConfiguration(used, pulled);
  }
}

// One-call low-power baseline for setup(): stop unused peripherals and park
// unused pins. `verbose` forwards to the pin dump for field debugging.
inline void begin(const AppConfig& cfg, bool verbose = false) {
  disableUnusedPeripherals();
  configureUnusedPins(cfg, verbose);
}

}  // namespace power
