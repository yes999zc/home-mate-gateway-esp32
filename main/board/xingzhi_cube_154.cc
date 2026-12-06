// SPDX-License-Identifier: AGPL-3.0-only
// Xingzhi Cube 1.54" ST7789 240x240 (Desk Mate Cube / CubeBox) board profile.
// Half-duplex only (Simplex I2S, no HW AEC reference).
// Preserves exact pins, 3 buttons (BOOT=IO0, VOL+=IO40, VOL-=IO39), RTC GPIO21
// power latch, and ADC2_CH6 / IO38 battery sensing.

#include "board/board.h"

#ifdef CONFIG_HM_BOARD_XINGZHI_CUBE_154

#include <button_gpio.h>
#include <driver/rtc_io.h>
#include <esp_log.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <iot_button.h>
#include <nvs_flash.h>

#include "board/power_manager.h"
#include "board/simplex_audio_codec.h"
#include "compact_display.h"
#include "spi_lcd_panel.h"

namespace hm {

namespace {
constexpr const char* kTag = "HM_BOARD_CUBE";
constexpr gpio_num_t kMicWs = GPIO_NUM_4;
constexpr gpio_num_t kMicSck = GPIO_NUM_5;
constexpr gpio_num_t kMicDin = GPIO_NUM_6;
constexpr gpio_num_t kSpkDout = GPIO_NUM_7;
constexpr gpio_num_t kSpkBclk = GPIO_NUM_15;
constexpr gpio_num_t kSpkLrck = GPIO_NUM_16;

constexpr gpio_num_t kBootBtn = GPIO_NUM_0;
constexpr gpio_num_t kVolUpBtn = GPIO_NUM_40;
constexpr gpio_num_t kVolDownBtn = GPIO_NUM_39;
constexpr gpio_num_t kPowerLatchPin = GPIO_NUM_21;
constexpr gpio_num_t kChargingPin = GPIO_NUM_38;

constexpr gpio_num_t kLcdSda = GPIO_NUM_10;
constexpr gpio_num_t kLcdScl = GPIO_NUM_9;
constexpr gpio_num_t kLcdDc = GPIO_NUM_8;
constexpr gpio_num_t kLcdCs = GPIO_NUM_14;
constexpr gpio_num_t kLcdRst = GPIO_NUM_18;
constexpr gpio_num_t kLcdBl = GPIO_NUM_13;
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

class XingzhiCube154Board : public Board {
public:
    bool Init(BoardCallbacks callbacks) override {
        callbacks_ = std::move(callbacks);
        ESP_LOGI(kTag, "Booting Xingzhi Cube 1.54\" 240x240 (Half-Duplex)");

        // Latch RTC GPIO21 high so battery power stays on after releasing power key.
        rtc_gpio_init(kPowerLatchPin);
        rtc_gpio_set_direction(kPowerLatchPin, RTC_GPIO_MODE_OUTPUT_ONLY);
        rtc_gpio_set_level(kPowerLatchPin, 1);

        InitDisplay();
        InitAudio();
        InitPowerManager();
        InitButtons();
        return true;
    }

    const char* ModelName() const override { return "xingzhi-cube-1.54tft"; }
    const char* AudioProfile() const override { return "esp32s3-simplex-16k-24k"; }
    bool SupportsFullDuplex() const override { return false; }

    std::vector<std::string> Capabilities() const override {
        return {
            "audio_in",
            "audio_out",
            "play_stream",
            "remote_mute",
            "display_image",
            "gateway_vad",
        };
    }

    AudioCodec* GetAudioCodec() override { return codec_.get(); }
    DisplayInterface* GetDisplay() override { return display_.get(); }

    bool HasBattery() const override { return power_ != nullptr && power_->HasValidReading(); }
    uint8_t GetBatteryLevel() const override { return power_ ? power_->GetBatteryLevel() : 0; }
    bool IsCharging() const override { return power_ && power_->IsCharging(); }

    void CycleBrightness() override {
        if (!panel_) return;
        const int cur = panel_->Brightness();
        const int next = (cur < 40) ? 65 : ((cur < 80) ? 100 : 30);
        panel_->SetBrightness(next);
        if (display_) {
            display_->ShowNotification("亮度 " + std::to_string(next) + "%");
        }
    }

private:
    void InitDisplay() {
        SpiLcdConfig lcd = {};
        lcd.spi_host = SPI3_HOST;
        lcd.mosi_gpio = kLcdSda;
        lcd.clk_gpio = kLcdScl;
        lcd.cs_gpio = kLcdCs;
        lcd.dc_gpio = kLcdDc;
        lcd.rst_gpio = kLcdRst;
        lcd.backlight_gpio = kLcdBl;
        lcd.backlight_invert = false;
        lcd.spi_mode = 3;
        lcd.pclk_hz = 80 * 1000 * 1000;
        lcd.width = 240;
        lcd.height = 240;
        lcd.swap_xy = false;
        lcd.mirror_x = false;
        lcd.mirror_y = false;
        lcd.invert_color = true;
        lcd.rgb_order = LCD_RGB_ELEMENT_ORDER_RGB;

        panel_ = std::make_unique<SpiLcdPanel>();
        if (panel_->Init(lcd)) {
            display_ = std::make_unique<CompactDisplay>(panel_.get());
            display_->Init();
        }
    }

    void InitAudio() {
        codec_ = std::make_unique<SimplexAudioCodec>(
            16000, 24000, kSpkBclk, kSpkLrck, kSpkDout, kMicSck, kMicWs, kMicDin, 70);
    }

    void InitPowerManager() {
        PowerManager::Config pcfg;
        pcfg.charging_pin = kChargingPin;
        pcfg.charging_active_low = false;
        pcfg.enable_pullup = false;
        pcfg.adc_unit = ADC_UNIT_2;
        pcfg.adc_channel = ADC_CHANNEL_6;
        pcfg.adc_min = 1970;
        pcfg.adc_max = 2430;
        power_ = std::make_unique<PowerManager>(pcfg);
    }

    void InitButtons() {
        auto make_btn = [](gpio_num_t pin, uint16_t long_ms) -> button_handle_t {
            button_config_t bcfg = {};
            bcfg.long_press_time = long_ms;
            bcfg.short_press_time = 50;
            button_gpio_config_t gcfg = {};
            gcfg.gpio_num = static_cast<int32_t>(pin);
            gcfg.active_level = 0;
            button_handle_t h = nullptr;
            iot_button_new_gpio_device(&bcfg, &gcfg, &h);
            return h;
        };

        boot_btn_ = make_btn(kBootBtn, 3000);
        if (boot_btn_) {
            iot_button_register_cb(
                boot_btn_, BUTTON_SINGLE_CLICK, nullptr,
                [](void*, void* usr) {
                    auto* s = static_cast<XingzhiCube154Board*>(usr);
                    if (s->callbacks_.on_action_press) s->callbacks_.on_action_press();
                },
                this);
            iot_button_register_cb(
                boot_btn_, BUTTON_LONG_PRESS_START, nullptr,
                [](void*, void* usr) {
                    auto* s = static_cast<XingzhiCube154Board*>(usr);
                    if (s->callbacks_.on_factory_reset) s->callbacks_.on_factory_reset();
                    else PerformFactoryResetAndReboot();
                },
                this);
        }

        // VOL+ short: +10 volume; long 1.5 s: cycle brightness 30% -> 65% -> 100%
        vol_up_btn_ = make_btn(kVolUpBtn, 1500);
        if (vol_up_btn_) {
            iot_button_register_cb(
                vol_up_btn_, BUTTON_SINGLE_CLICK, nullptr,
                [](void*, void* usr) {
                    auto* s = static_cast<XingzhiCube154Board*>(usr);
                    if (s->callbacks_.on_volume_step) s->callbacks_.on_volume_step(+10);
                },
                this);
            iot_button_register_cb(
                vol_up_btn_, BUTTON_LONG_PRESS_START, nullptr,
                [](void*, void* usr) {
                    auto* s = static_cast<XingzhiCube154Board*>(usr);
                    // Defer off esp_timer task (zero DisplayLockGuard inside esp_timer).
                    if (s->callbacks_.on_brightness_cycle) s->callbacks_.on_brightness_cycle();
                },
                this);
        }

        // VOL- short: -10 volume; long 1.5 s: toggle confirmed mute
        vol_down_btn_ = make_btn(kVolDownBtn, 1500);
        if (vol_down_btn_) {
            iot_button_register_cb(
                vol_down_btn_, BUTTON_SINGLE_CLICK, nullptr,
                [](void*, void* usr) {
                    auto* s = static_cast<XingzhiCube154Board*>(usr);
                    if (s->callbacks_.on_volume_step) s->callbacks_.on_volume_step(-10);
                },
                this);
            iot_button_register_cb(
                vol_down_btn_, BUTTON_LONG_PRESS_START, nullptr,
                [](void*, void* usr) {
                    auto* s = static_cast<XingzhiCube154Board*>(usr);
                    if (s->callbacks_.on_mute_toggle) s->callbacks_.on_mute_toggle();
                },
                this);
        }
    }

    BoardCallbacks callbacks_;
    std::unique_ptr<SpiLcdPanel> panel_;
    std::unique_ptr<CompactDisplay> display_;
    std::unique_ptr<SimplexAudioCodec> codec_;
    std::unique_ptr<PowerManager> power_;
    button_handle_t boot_btn_ = nullptr;
    button_handle_t vol_up_btn_ = nullptr;
    button_handle_t vol_down_btn_ = nullptr;
};

std::unique_ptr<Board> CreateSelectedBoard() {
    return std::make_unique<XingzhiCube154Board>();
}

}  // namespace hm

#endif  // CONFIG_HM_BOARD_XINGZHI_CUBE_154
