// SPDX-License-Identifier: AGPL-3.0-only
// Generic Headless ESP32-S3 board profile (CONFIG_HM_UI_NONE, zero LVGL).
// Uses Kconfig-configurable I2S mic/speaker pins, BOOT action key, and optional
// WS2812 or single-GPIO status LED driven by CoreFrame::AssistantState.

#include "board/board.h"

#ifdef CONFIG_HM_BOARD_HEADLESS_GENERIC

#include <button_gpio.h>
#include <esp_log.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <iot_button.h>
#include <nvs_flash.h>

#include "board/simplex_audio_codec.h"
#include "ui/headless_led_ui.h"

namespace hm {

namespace {
constexpr const char* kTag = "HM_BOARD_HEADLESS";
}  // namespace

void PerformFactoryResetAndReboot() {
    ESP_LOGW(kTag, "BOOT 3 s long-press: factory reset");
    nvs_flash_erase();
    nvs_flash_init();
    const esp_partition_t* ota = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
    if (ota != nullptr) {
        esp_partition_erase_range(ota, 0, ota->size);
    }
    vTaskDelay(pdMS_TO_TICKS(800));
    esp_restart();
}

class GenericHeadlessBoard : public Board {
public:
    bool Init(BoardCallbacks callbacks) override {
        callbacks_ = std::move(callbacks);
        ESP_LOGI(kTag, "Booting Generic Headless ESP32-S3 (zero LVGL, Half-Duplex)");

        codec_ = std::make_unique<SimplexAudioCodec>(
            16000,
            24000,
            static_cast<gpio_num_t>(CONFIG_HM_HEADLESS_I2S_SPK_BCLK),
            static_cast<gpio_num_t>(CONFIG_HM_HEADLESS_I2S_SPK_WS),
            static_cast<gpio_num_t>(CONFIG_HM_HEADLESS_I2S_SPK_DOUT),
            static_cast<gpio_num_t>(CONFIG_HM_HEADLESS_I2S_MIC_SCK),
            static_cast<gpio_num_t>(CONFIG_HM_HEADLESS_I2S_MIC_WS),
            static_cast<gpio_num_t>(CONFIG_HM_HEADLESS_I2S_MIC_DIN),
            70);

        HeadlessLedKind led_kind = HeadlessLedKind::kNone;
        gpio_num_t led_pin = GPIO_NUM_NC;
#ifdef CONFIG_HM_HEADLESS_LED_WS2812
        led_kind = HeadlessLedKind::kWs2812;
        led_pin = static_cast<gpio_num_t>(CONFIG_HM_HEADLESS_LED_GPIO_NUM);
#elif defined(CONFIG_HM_HEADLESS_LED_GPIO)
        led_kind = HeadlessLedKind::kGpio;
        led_pin = static_cast<gpio_num_t>(CONFIG_HM_HEADLESS_LED_GPIO_NUM);
#endif
        display_ = std::make_unique<HeadlessLedUi>(led_kind, led_pin);

        button_config_t bcfg = {};
        bcfg.long_press_time = 3000;
        bcfg.short_press_time = 50;
        button_gpio_config_t gcfg = {};
        gcfg.gpio_num = CONFIG_HM_HEADLESS_BOOT_GPIO;
        gcfg.active_level = 0;
        if (iot_button_new_gpio_device(&bcfg, &gcfg, &boot_btn_) == ESP_OK &&
            boot_btn_ != nullptr) {
            iot_button_register_cb(
                boot_btn_, BUTTON_SINGLE_CLICK, nullptr,
                [](void*, void* usr) {
                    auto* s = static_cast<GenericHeadlessBoard*>(usr);
                    if (s->callbacks_.on_action_press) s->callbacks_.on_action_press();
                },
                this);
            iot_button_register_cb(
                boot_btn_, BUTTON_LONG_PRESS_START, nullptr,
                [](void*, void* usr) {
                    auto* s = static_cast<GenericHeadlessBoard*>(usr);
                    if (s->callbacks_.on_factory_reset) s->callbacks_.on_factory_reset();
                    else PerformFactoryResetAndReboot();
                },
                this);
        }
        return true;
    }

    const char* ModelName() const override { return "esp32s3-headless"; }
    const char* AudioProfile() const override { return "esp32s3-simplex-16k-24k"; }
    bool SupportsFullDuplex() const override { return false; }

    std::vector<std::string> Capabilities() const override {
        return {
            "audio_in",
            "audio_out",
            "play_stream",
            "remote_mute",
            "gateway_vad",
        };
    }

    AudioCodec* GetAudioCodec() override { return codec_.get(); }
    DisplayInterface* GetDisplay() override { return display_.get(); }

private:
    BoardCallbacks callbacks_;
    std::unique_ptr<SimplexAudioCodec> codec_;
    std::unique_ptr<HeadlessLedUi> display_;
    button_handle_t boot_btn_ = nullptr;
};

std::unique_ptr<Board> CreateSelectedBoard() {
    return std::make_unique<GenericHeadlessBoard>();
}

}  // namespace hm

#endif  // CONFIG_HM_BOARD_HEADLESS_GENERIC
