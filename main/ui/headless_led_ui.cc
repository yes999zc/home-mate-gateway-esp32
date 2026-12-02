// SPDX-License-Identifier: AGPL-3.0-only
// Tier 3 (CONFIG_HM_UI_NONE) Headless LED presentation implementation.

#include "ui/headless_led_ui.h"

#include <esp_log.h>

namespace hm {

namespace {
constexpr const char* kTag = "HM_LED_UI";
}  // namespace

HeadlessLedUi::HeadlessLedUi(HeadlessLedKind kind, gpio_num_t gpio)
    : kind_(kind), gpio_(gpio) {
    if (gpio_ == GPIO_NUM_NC || static_cast<int>(gpio_) < 0) {
        kind_ = HeadlessLedKind::kNone;
        return;
    }

    if (kind_ == HeadlessLedKind::kGpio) {
        gpio_config_t io = {};
        io.pin_bit_mask = 1ULL << static_cast<uint32_t>(gpio_);
        io.mode = GPIO_MODE_OUTPUT;
        gpio_config(&io);
        gpio_set_level(gpio_, 0);
        ESP_LOGI(kTag, "Headless GPIO status LED ready on GPIO%d", static_cast<int>(gpio_));
    } else if (kind_ == HeadlessLedKind::kWs2812) {
        led_strip_config_t strip_cfg = {};
        strip_cfg.strip_gpio_num = static_cast<int>(gpio_);
        strip_cfg.max_leds = 1;
        strip_cfg.led_model = LED_MODEL_WS2812;
        strip_cfg.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB;

        led_strip_rmt_config_t rmt_cfg = {};
        rmt_cfg.resolution_hz = 10 * 1000 * 1000;
        if (led_strip_new_rmt_device(&strip_cfg, &rmt_cfg, &strip_) != ESP_OK) {
            ESP_LOGW(kTag, "WS2812 init failed on GPIO%d; running silent", static_cast<int>(gpio_));
            strip_ = nullptr;
            kind_ = HeadlessLedKind::kNone;
        } else {
            SetRgbLocked(4, 12, 16);
            ESP_LOGI(kTag, "Headless WS2812 status LED ready on GPIO%d", static_cast<int>(gpio_));
        }
    }
}

HeadlessLedUi::~HeadlessLedUi() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (strip_ != nullptr) {
        led_strip_clear(strip_);
        led_strip_del(strip_);
        strip_ = nullptr;
    }
}

void HeadlessLedUi::SetRgbLocked(uint8_t r, uint8_t g, uint8_t b) {
    if (kind_ == HeadlessLedKind::kGpio) {
        gpio_set_level(gpio_, (r > 0 || g > 0 || b > 0) ? 1 : 0);
    } else if (kind_ == HeadlessLedKind::kWs2812 && strip_ != nullptr) {
        led_strip_set_pixel(strip_, 0, r, g, b);
        led_strip_refresh(strip_);
    }
}

void HeadlessLedUi::ApplyStateLocked() {
    if (muted_ || last_state_ == "muted") {
        SetRgbLocked(28, 0, 0);  // muted red
        return;
    }
    if (last_state_ == "wake" || last_state_ == "listening") {
        SetRgbLocked(0, 36, 12);  // bright green
    } else if (last_state_ == "thinking") {
        SetRgbLocked(32, 20, 0);  // warm amber
    } else if (last_state_ == "speaking") {
        SetRgbLocked(0, 18, 40);  // calm blue
    } else if (last_state_ == "music") {
        SetRgbLocked(24, 6, 36);  // soft purple
    } else if (last_state_ == "error") {
        SetRgbLocked(48, 0, 0);   // alert red
    } else {
        SetRgbLocked(2, 8, 10);   // idle dim cyan
    }
}

void HeadlessLedUi::SetAssistantState(const std::string& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    last_state_ = state;
    ApplyStateLocked();
}

void HeadlessLedUi::SetMuteState(bool muted, bool synced) {
    (void)synced;
    std::lock_guard<std::mutex> lock(mutex_);
    muted_ = muted;
    ApplyStateLocked();
}

}  // namespace hm
