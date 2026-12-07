// SPDX-License-Identifier: AGPL-3.0-only
// Non-fatal atomic PowerManager (ADC initialized strictly before esp_timer start;
// zero ESP_ERROR_CHECK on runtime adc_oneshot_read; zero LVGL calls in timer).

#ifndef HM_BOARD_POWER_MANAGER_H_
#define HM_BOARD_POWER_MANAGER_H_

#include <atomic>
#include <cstdint>
#include <driver/gpio.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <vector>

namespace hm {

class PowerManager {
public:
    struct Config {
        gpio_num_t charging_pin = GPIO_NUM_48;
        bool charging_active_low = true;
        bool enable_pullup = true;
        adc_unit_t adc_unit = ADC_UNIT_1;
        adc_channel_t adc_channel = ADC_CHANNEL_0;
        uint16_t adc_min = 2040;
        uint16_t adc_max = 2430;
    };

    explicit PowerManager(Config cfg) : cfg_(cfg) {
        if (cfg_.charging_pin != GPIO_NUM_NC) {
            gpio_config_t io = {};
            io.intr_type = GPIO_INTR_DISABLE;
            io.mode = GPIO_MODE_INPUT;
            io.pin_bit_mask = 1ULL << static_cast<uint32_t>(cfg_.charging_pin);
            io.pull_up_en = cfg_.enable_pullup ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
            io.pull_down_en = GPIO_PULLDOWN_DISABLE;
            gpio_config(&io);
        }

        // Initialize ADC strictly BEFORE starting the periodic esp_timer.
        adc_oneshot_unit_init_cfg_t unit_cfg = {};
        unit_cfg.unit_id = cfg_.adc_unit;
        unit_cfg.ulp_mode = ADC_ULP_MODE_DISABLE;
        if (adc_oneshot_new_unit(&unit_cfg, &adc_handle_) == ESP_OK && adc_handle_ != nullptr) {
            adc_oneshot_chan_cfg_t ch_cfg = {};
            ch_cfg.atten = ADC_ATTEN_DB_12;
            ch_cfg.bitwidth = ADC_BITWIDTH_12;
            if (adc_oneshot_config_channel(adc_handle_, cfg_.adc_channel, &ch_cfg) != ESP_OK) {
                ESP_LOGW("HM_PWR", "ADC channel config failed; battery sense disabled");
                adc_oneshot_del_unit(adc_handle_);
                adc_handle_ = nullptr;
            }
        } else {
            ESP_LOGW("HM_PWR", "ADC unit init failed; battery sense disabled");
        }

        SampleChargingPin();
        ReadAdcOnce();

        esp_timer_create_args_t targs = {};
        targs.callback = [](void* arg) {
            static_cast<PowerManager*>(arg)->Tick();
        };
        targs.arg = this;
        targs.dispatch_method = ESP_TIMER_TASK;
        targs.name = "hm_pwr_timer";
        targs.skip_unhandled_events = true;
        if (esp_timer_create(&targs, &timer_) == ESP_OK) {
            esp_timer_start_periodic(timer_, 1000000ULL);
        }
    }

    ~PowerManager() {
        if (timer_ != nullptr) {
            esp_timer_stop(timer_);
            esp_timer_delete(timer_);
        }
        if (adc_handle_ != nullptr) {
            adc_oneshot_del_unit(adc_handle_);
        }
    }

    bool HasValidReading() const {
        return has_valid_reading_.load(std::memory_order_acquire);
    }

    bool IsCharging() const {
        if (has_valid_reading_.load(std::memory_order_acquire) &&
            battery_level_.load(std::memory_order_relaxed) >= 100) {
            return false;
        }
        return is_charging_.load(std::memory_order_relaxed);
    }

    // Raw hardware CHRG# pin state (unmasked at 100% battery) for BacklightPowerPolicy
    // so USB-powered devices at 100% battery do not falsely dim after 60 s.
    bool RawChargingPinActive() const {
        return is_charging_.load(std::memory_order_relaxed);
    }

    uint8_t GetBatteryLevel() const {
        return static_cast<uint8_t>(battery_level_.load(std::memory_order_relaxed));
    }

private:
    bool SampleChargingPin() {
        if (cfg_.charging_pin == GPIO_NUM_NC) {
            return false;
        }
        const int lvl = gpio_get_level(cfg_.charging_pin);
        const bool chg = cfg_.charging_active_low ? (lvl == 0) : (lvl == 1);
        const bool prev = is_charging_.exchange(chg, std::memory_order_relaxed);
        return prev != chg;
    }

    void Tick() {
        if (SampleChargingPin()) {
            ReadAdcOnce();
            return;
        }
        if (samples_.size() < 3 || (++ticks_ % 60) == 0) {
            ReadAdcOnce();
        }
    }

    void ReadAdcOnce() {
        if (adc_handle_ == nullptr) return;
        int raw = 0;
        // Non-fatal: never abort if Wi-Fi shares ADC2!
        if (adc_oneshot_read(adc_handle_, cfg_.adc_channel, &raw) != ESP_OK) {
            return;
        }
        samples_.push_back(static_cast<uint16_t>(raw));
        if (samples_.size() > 3) {
            samples_.erase(samples_.begin());
        }
        uint32_t avg = 0;
        for (uint16_t v : samples_) avg += v;
        avg /= static_cast<uint32_t>(samples_.size());

        uint32_t pct = 0;
        if (avg <= cfg_.adc_min) {
            pct = 0;
        } else if (avg >= cfg_.adc_max) {
            pct = 100;
        } else {
            pct = ((avg - cfg_.adc_min) * 100U) / (cfg_.adc_max - cfg_.adc_min);
        }
        battery_level_.store(pct, std::memory_order_relaxed);
        const bool first_valid = !has_valid_reading_.exchange(true, std::memory_order_acq_rel);
        if (first_valid) {
            ESP_LOGI("HM_PWR", "Battery ADC ready: raw=%d pct=%lu%% charging=%d", raw,
                     static_cast<unsigned long>(pct), is_charging_.load() ? 1 : 0);
        }
    }

    Config cfg_;
    adc_oneshot_unit_handle_t adc_handle_ = nullptr;
    esp_timer_handle_t timer_ = nullptr;
    std::vector<uint16_t> samples_;
    std::atomic<bool> has_valid_reading_{false};
    std::atomic<uint32_t> battery_level_{0};
    std::atomic<bool> is_charging_{false};
    int ticks_ = 0;
};

}  // namespace hm

#endif  // HM_BOARD_POWER_MANAGER_H_
