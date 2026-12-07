// SPDX-License-Identifier: AGPL-3.0-only
// Pure C++17 host-testable weather model, WMO icon classifier, and plain-HTTP JSON parsers.

#ifndef HM_UI_WEATHER_CLIENT_H_
#define HM_UI_WEATHER_CLIENT_H_

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace hm {

enum class WeatherKind : uint8_t {
    kUnknown = 0,
    kSun = 1,
    kCloud = 2,
    kRain = 3,
    kSnow = 4,
};

struct WeatherData {
    bool valid = false;
    int16_t temp_c = 0;
    uint8_t wmo_code = 0;
    WeatherKind kind = WeatherKind::kUnknown;
    bool from_core = false;
};

inline WeatherKind ClassifyWmoWeather(uint8_t wmo_code) {
    if (wmo_code <= 1U) {
        return WeatherKind::kSun;
    }
    if (wmo_code <= 3U || wmo_code == 45U || wmo_code == 48U) {
        return WeatherKind::kCloud;
    }
    if ((wmo_code >= 71U && wmo_code <= 77U) || wmo_code == 85U || wmo_code == 86U) {
        return WeatherKind::kSnow;
    }
    if ((wmo_code >= 51U && wmo_code <= 67U) || (wmo_code >= 80U && wmo_code <= 82U) ||
        (wmo_code >= 95U && wmo_code <= 99U)) {
        return WeatherKind::kRain;
    }
    return WeatherKind::kCloud;
}

inline const char* WeatherIconFilename(WeatherKind kind) {
    switch (kind) {
        case WeatherKind::kSun:
            return "ic_wx_sun.png";
        case WeatherKind::kRain:
            return "ic_wx_rain.png";
        case WeatherKind::kSnow:
            return "ic_wx_snow.png";
        case WeatherKind::kCloud:
        case WeatherKind::kUnknown:
        default:
            return "ic_wx_cloud.png";
    }
}

namespace weather_detail {

inline bool ExtractJsonNumberAfter(const std::string& json, size_t start_pos, const char* key,
                                   double* out_val) {
    if (key == nullptr || out_val == nullptr || start_pos >= json.size()) {
        return false;
    }
    const std::string needle = std::string("\"") + key + "\"";
    size_t pos = json.find(needle, start_pos);
    if (pos == std::string::npos) {
        return false;
    }
    pos += needle.size();
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' ||
                                 json[pos] == '\n')) {
        ++pos;
    }
    if (pos >= json.size() || json[pos] != ':') {
        return false;
    }
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' ||
                                 json[pos] == '\n')) {
        ++pos;
    }
    if (pos >= json.size()) {
        return false;
    }
    char* end_ptr = nullptr;
    const double val = std::strtod(json.c_str() + pos, &end_ptr);
    if (end_ptr == json.c_str() + pos || !std::isfinite(val)) {
        return false;
    }
    *out_val = val;
    return true;
}

}  // namespace weather_detail

// Parses http://ip-api.com/json/?fields=status,lat,lon response.
inline bool ParseIpGeoLocationJson(const std::string& json, double* out_lat, double* out_lon) {
    if (out_lat == nullptr || out_lon == nullptr) {
        return false;
    }
    if (json.find("\"success\"") == std::string::npos) {
        return false;
    }
    double lat = 0.0;
    double lon = 0.0;
    if (!weather_detail::ExtractJsonNumberAfter(json, 0, "lat", &lat) ||
        !weather_detail::ExtractJsonNumberAfter(json, 0, "lon", &lon)) {
        return false;
    }
    if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) {
        return false;
    }
    *out_lat = lat;
    *out_lon = lon;
    return true;
}

// Parses http://api.open-meteo.com/v1/forecast?...&current=temperature_2m,weather_code response.
inline bool ParseOpenMeteoCurrentJson(const std::string& json,
                                      int16_t* out_temp_c,
                                      uint8_t* out_wmo_code) {
    if (out_temp_c == nullptr || out_wmo_code == nullptr) {
        return false;
    }
    // Anchor inside the "current":{...} object so "current_units" strings are skipped.
    size_t cur_pos = json.find("\"current\"");
    if (cur_pos == std::string::npos) {
        return false;
    }
    double temp = 0.0;
    double code = 0.0;
    if (!weather_detail::ExtractJsonNumberAfter(json, cur_pos, "temperature_2m", &temp) ||
        !weather_detail::ExtractJsonNumberAfter(json, cur_pos, "weather_code", &code)) {
        return false;
    }
    if (temp < -60.0 || temp > 65.0 || code < 0.0 || code > 99.0) {
        return false;
    }
    *out_temp_c = static_cast<int16_t>(std::lround(temp));
    *out_wmo_code = static_cast<uint8_t>(std::lround(code));
    return true;
}

}  // namespace hm

#endif  // HM_UI_WEATHER_CLIENT_H_
