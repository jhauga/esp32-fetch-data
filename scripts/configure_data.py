"""Make the data source plug-and-play from data/config.json.

PlatformIO runs this before compiling. It reads the `data` block from
data/config.json and injects the URL and request timeout as compile-time
defaults, so the firmware fetches the configured source even in the Wokwi
simulator, which never loads config.json.

Without this the simulator would fall back to the sample URL compiled into
src/Config.h and fetch something other than what config.json names, which is
confusing precisely when the simulator is being used to check a config change.

On real hardware config.json is still read from LittleFS at runtime and
overrides these defaults with the same values, so config.json stays the single
source of truth. Change config.json, rebuild, done.
"""

import json
import os

Import("env")  # noqa: F821  (provided by PlatformIO)


def load_data_config():
    """Return the data dict from data/config.json, or {} on any problem."""
    path = os.path.join(env["PROJECT_DIR"], "data", "config.json")  # noqa: F821
    try:
        with open(path, "r", encoding="utf-8") as handle:
            return json.load(handle).get("data", {}) or {}
    except (OSError, ValueError) as exc:
        print("configure_data: could not read data/config.json (%s); "
              "using built-in defaults." % exc)
        return {}


def parse_timeout(value, fallback=10000):
    """Return a positive millisecond timeout, or the fallback."""
    try:
        timeout = int(value)
        return timeout if timeout > 0 else fallback
    except (TypeError, ValueError):
        return fallback


data = load_data_config()
url = str(data.get("url", "") or "").strip()
timeout = parse_timeout(data.get("httpTimeoutMs", 10000))

defaults = {"DATA_TIMEOUT_DEFAULT": "%dUL" % timeout}

# An empty url keeps the built-in sample so the firmware always has somewhere to
# fetch from. A URL carries characters the shell would otherwise eat (&, ?, =),
# so it goes through StringifyMacro rather than being quoted by hand.
if url:
    defaults["DATA_URL_DEFAULT"] = env.StringifyMacro(url)  # noqa: F821
else:
    print("configure_data: no data.url in config.json; keeping the built-in "
          "sample URL.")

env.Append(CPPDEFINES=[(name, value) for name, value in defaults.items()])  # noqa: F821

print("configure_data: url='%s' timeout=%dms" % (url or "<built-in>", timeout))
