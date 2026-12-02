// SPDX-License-Identifier: AGPL-3.0-only
// Tier 3 (CONFIG_HM_UI_NONE): Headless Presentation Sink (zero LVGL).
// Maps CoreFrame::AssistantState onto an optional WS2812 RGB or GPIO LED.

#ifndef HM_UI_HEADLESS_LED_UI_H_
#define HM_UI_HEADLESS_LED_UI_H_

#include <driver/gpio.h>
#include <led_strip.h>
#include <mutex>

#include "ui/display_interface.h"

namespace hm {

enum class HeadlessLedKind : uint8_t {
    kNone = 0,
    kGpio = 1,
    kWs2812 = 2,
};

class HeadlessLedUi : public DisplayInterface {
public:
    HeadlessLedUi(HeadlessLedKind kind, gpio_num_t gpio);
    ~HeadlessLedUi() override;

    void SetAssistantState(const std::string& state) override;
    void SetMuteState(bool muted, bool synced) override;

private:
    void SetRgbLocked(uint8_t r, uint8_t g, uint8_t b);
    void ApplyStateLocked();

    std::mutex mutex_;
    HeadlessLedKind kind_ = HeadlessLedKind::kNone;
    gpio_num_t gpio_ = GPIO_NUM_NC;
    led_strip_handle_t strip_ = nullptr;
    bool muted_ = false;
    std::string last_state_ = "idle";
};

}  // namespace hm

#endif  // HM_UI_HEADLESS_LED_UI_H_
