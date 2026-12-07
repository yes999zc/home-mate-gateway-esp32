// SPDX-License-Identifier: AGPL-3.0-only
// Lightweight plain-HTTP Open-Meteo background weather fetcher (0 KB TLS RAM).
// Serves as automatic fallback when Core does not push weather_set frames.

#ifndef HM_NET_WEATHER_FETCHER_H_
#define HM_NET_WEATHER_FETCHER_H_

#include <atomic>
#include <functional>

#include "ui/weather_client.h"

namespace hm {

class WeatherFetcher {
public:
    using OnWeatherCb = std::function<void(const WeatherData&)>;
    using IsOnlineCb = std::function<bool()>;

    WeatherFetcher() = default;
    ~WeatherFetcher();

    WeatherFetcher(const WeatherFetcher&) = delete;
    WeatherFetcher& operator=(const WeatherFetcher&) = delete;

    void Start(IsOnlineCb is_online, OnWeatherCb on_weather);
    void NotifyCoreWeatherReceived() { core_override_.store(true, std::memory_order_release); }

private:
    static void TaskEntry(void* arg);
    void RunLoop();
    bool HttpGetSmall(const char* url, std::string* out_body);

    IsOnlineCb is_online_;
    OnWeatherCb on_weather_;
    std::atomic<bool> started_{false};
    std::atomic<bool> stop_{false};
    std::atomic<bool> core_override_{false};
    bool has_coords_ = false;
    double lat_ = 0.0;
    double lon_ = 0.0;
};

}  // namespace hm

#endif  // HM_NET_WEATHER_FETCHER_H_
