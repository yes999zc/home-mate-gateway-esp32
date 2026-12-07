#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Host C++17 (-fno-exceptions -fno-rtti) tests for WeatherClient parsers & WMO mapping."""

from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent.parent

HARNESS_CPP = r"""
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string>

#include "ui/weather_client.h"

int main() {
    using namespace hm;

    // 1. WMO code classification + SVG-baked icon mapping
    assert(ClassifyWmoWeather(0) == WeatherKind::kSun);
    assert(ClassifyWmoWeather(1) == WeatherKind::kSun);
    assert(ClassifyWmoWeather(2) == WeatherKind::kCloud);
    assert(ClassifyWmoWeather(3) == WeatherKind::kCloud);
    assert(ClassifyWmoWeather(45) == WeatherKind::kCloud);
    assert(ClassifyWmoWeather(61) == WeatherKind::kRain);
    assert(ClassifyWmoWeather(80) == WeatherKind::kRain);
    assert(ClassifyWmoWeather(95) == WeatherKind::kRain);
    assert(ClassifyWmoWeather(71) == WeatherKind::kSnow);
    assert(ClassifyWmoWeather(85) == WeatherKind::kSnow);

    assert(std::strcmp(WeatherIconFilename(WeatherKind::kSun), "ic_wx_sun.png") == 0);
    assert(std::strcmp(WeatherIconFilename(WeatherKind::kCloud), "ic_wx_cloud.png") == 0);
    assert(std::strcmp(WeatherIconFilename(WeatherKind::kRain), "ic_wx_rain.png") == 0);
    assert(std::strcmp(WeatherIconFilename(WeatherKind::kSnow), "ic_wx_snow.png") == 0);

    // 2. IP geolocation parser
    {
        double lat = 0.0, lon = 0.0;
        assert(ParseIpGeoLocationJson(
            R"({"status":"success","lat":31.2304,"lon":121.4737})", &lat, &lon));
        assert(std::fabs(lat - 31.2304) < 1e-4);
        assert(std::fabs(lon - 121.4737) < 1e-4);

        assert(!ParseIpGeoLocationJson(R"({"status":"fail","message":"reserved range"})", &lat, &lon));
        assert(!ParseIpGeoLocationJson(R"({"status":"success","lat":99.0,"lon":121.0})", &lat, &lon));
    }

    // 3. Open-Meteo current weather JSON parser (must skip current_units string keys)
    {
        int16_t temp_c = 0;
        uint8_t wmo = 0;
        const std::string sample =
            R"({"latitude":39.9,"current_units":{"temperature_2m":"°C","weather_code":"wmo code"},"current":{"time":"2026-12-07T01:45","interval":900,"temperature_2m":21.6,"weather_code":2}})";
        assert(ParseOpenMeteoCurrentJson(sample, &temp_c, &wmo));
        assert(temp_c == 22);
        assert(wmo == 2);

        const std::string subzero =
            R"({"current":{"temperature_2m":-4.7,"weather_code":73}})";
        assert(ParseOpenMeteoCurrentJson(subzero, &temp_c, &wmo));
        assert(temp_c == -5);
        assert(wmo == 73);
        assert(ClassifyWmoWeather(wmo) == WeatherKind::kSnow);

        // Out-of-range / malformed rejected cleanly
        assert(!ParseOpenMeteoCurrentJson(R"({"current":{"temperature_2m":120.0,"weather_code":0}})", &temp_c, &wmo));
        assert(!ParseOpenMeteoCurrentJson(R"({"current":{"temperature_2m":20.0,"weather_code":150}})", &temp_c, &wmo));
        assert(!ParseOpenMeteoCurrentJson(R"({"current_units":{"temperature_2m":"°C"}})", &temp_c, &wmo));
    }

    std::cout << "test_weather_client: ALL PASSED\n";
    return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        src = tmp / "harness.cc"
        exe = tmp / "test_weather_client"
        src.write_text(HARNESS_CPP, encoding="utf-8")
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-O2",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fno-exceptions",
                "-fno-rtti",
                "-I",
                str(ROOT / "main"),
                str(src),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
