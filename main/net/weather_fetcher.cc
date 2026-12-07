// SPDX-License-Identifier: AGPL-3.0-only
// Lightweight plain-HTTP Open-Meteo background weather fetcher (0 KB TLS RAM).

#include "net/weather_fetcher.h"

#include <algorithm>
#include <cstdio>
#include <esp_http_client.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace hm {

namespace {
constexpr const char* kTag = "HM_WX";
constexpr size_t kMaxHttpBodyBytes = 1024;
constexpr uint32_t kRefreshSuccessSec = 30 * 60;  // 30 minutes
constexpr uint32_t kRefreshRetrySec = 60;         // 1 minute on transient failure
}  // namespace

WeatherFetcher::~WeatherFetcher() {
    stop_.store(true, std::memory_order_release);
}

void WeatherFetcher::Start(IsOnlineCb is_online, OnWeatherCb on_weather) {
    if (started_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    is_online_ = std::move(is_online);
    on_weather_ = std::move(on_weather);
    xTaskCreatePinnedToCore(TaskEntry, "hm_weather", 4096, this, 1, nullptr, 0);
}

void WeatherFetcher::TaskEntry(void* arg) {
    auto* self = static_cast<WeatherFetcher*>(arg);
    if (self != nullptr) {
        self->RunLoop();
    }
    vTaskDelete(nullptr);
}

bool WeatherFetcher::HttpGetSmall(const char* url, std::string* out_body) {
    if (url == nullptr || out_body == nullptr) {
        return false;
    }
    out_body->clear();

    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.timeout_ms = 4000;
    cfg.buffer_size = 512;
    cfg.buffer_size_tx = 256;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == nullptr) {
        return false;
    }

    bool ok = false;
    if (esp_http_client_open(client, 0) == ESP_OK) {
        const int64_t content_len = esp_http_client_fetch_headers(client);
        const int status = esp_http_client_get_status_code(client);
        if (status == 200 && content_len >= -1 && content_len <= 4096) {
            char buf[256];
            while (out_body->size() < kMaxHttpBodyBytes) {
                const int r = esp_http_client_read(
                    client, buf,
                    static_cast<int>(std::min<size_t>(sizeof(buf),
                                                      kMaxHttpBodyBytes - out_body->size())));
                if (r <= 0) {
                    break;
                }
                out_body->append(buf, static_cast<size_t>(r));
            }
            ok = !out_body->empty();
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return ok;
}

void WeatherFetcher::RunLoop() {
    // Let Wi-Fi, mDNS, and Core WebSocket handshake settle before polling weather.
    vTaskDelay(pdMS_TO_TICKS(5000));

    while (!stop_.load(std::memory_order_acquire)) {
        if (core_override_.load(std::memory_order_acquire)) {
            vTaskDelay(pdMS_TO_TICKS(10000));
            continue;
        }
        if (is_online_ && !is_online_()) {
            vTaskDelay(pdMS_TO_TICKS(3000));
            continue;
        }

        if (!has_coords_) {
            std::string geo_body;
            if (HttpGetSmall("http://ip-api.com/json/?fields=status,lat,lon", &geo_body)) {
                double lat = 0.0, lon = 0.0;
                if (ParseIpGeoLocationJson(geo_body, &lat, &lon)) {
                    lat_ = lat;
                    lon_ = lon;
                    has_coords_ = true;
                    ESP_LOGI(kTag, "Resolved coarse weather coords (%.2f, %.2f)", lat_, lon_);
                }
            }
        }

        bool fetched = false;
        if (has_coords_ && !core_override_.load(std::memory_order_acquire)) {
            char url[192];
            std::snprintf(
                url, sizeof(url),
                "http://api.open-meteo.com/v1/forecast?latitude=%.3f&longitude=%.3f&current=temperature_2m,weather_code",
                lat_, lon_);
            std::string wx_body;
            if (HttpGetSmall(url, &wx_body)) {
                int16_t temp_c = 0;
                uint8_t wmo = 0;
                if (ParseOpenMeteoCurrentJson(wx_body, &temp_c, &wmo)) {
                    WeatherData wd;
                    wd.valid = true;
                    wd.temp_c = temp_c;
                    wd.wmo_code = wmo;
                    wd.kind = ClassifyWmoWeather(wmo);
                    wd.from_core = false;
                    if (!core_override_.load(std::memory_order_acquire) && on_weather_) {
                        on_weather_(wd);
                    }
                    ESP_LOGI(kTag, "Weather updated: %d C (wmo=%u)", static_cast<int>(temp_c),
                             static_cast<unsigned>(wmo));
                    fetched = true;
                }
            }
        }

        const uint32_t wait_sec = fetched ? kRefreshSuccessSec : kRefreshRetrySec;
        for (uint32_t s = 0; s < wait_sec && !stop_.load(std::memory_order_acquire); ++s) {
            if (core_override_.load(std::memory_order_acquire)) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
}

}  // namespace hm
