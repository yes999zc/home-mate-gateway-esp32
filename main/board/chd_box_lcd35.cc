// SPDX-License-Identifier: AGPL-3.0-only
// CHD-ESP32-S3-BOX 3.5" ST7796 Landscape board profile.
// Full-Duplex S2S capable (ES8311 DAC + ES7210 TDM HW-ref AEC, FT6336 touch, ICM-42607 IMU).

#include "board/board.h"

#ifdef CONFIG_HM_BOARD_CHD_BOX_LCD35

#include <button_gpio.h>
#include <cstdio>
#include <driver/i2c_master.h>
#include <esp_log.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <iot_button.h>
#include <mutex>
#include <nvs.h>
#include <nvs_flash.h>

#include "board/box_audio_codec.h"
#include "board/chd_box_config.h"
#include "board/icm42607.h"
#include "board/power_manager.h"
#include "phase_b_display.h"
#include "spi_lcd_panel.h"
#include "touch_ft6336.h"

namespace hm {

namespace {
constexpr const char* kTag = "HM_BOARD_CHD";
}  // namespace

void PerformFactoryResetAndReboot() {
    ESP_LOGW(kTag, "BOOT 3 s long-press: factory reset (erasing NVS + otadata)");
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

class ChdBoxLcd35Board : public Board {
public:
    bool Init(BoardCallbacks callbacks) override {
        callbacks_ = std::move(callbacks);
        ESP_LOGI(kTag, "Booting CHD-ESP32-S3-BOX 3.5\" (reset_reason=%d)",
                 static_cast<int>(esp_reset_reason()));

        InitI2c();
        const bool imu_ok = imu_.Init(i2c_bus_);
        InitDisplayAndTouch();
        InitRotation(imu_ok);
        InitAudio();
        InitPowerManager();
        InitBootButton();
        return true;
    }

    const char* ModelName() const override { return "chd-esp32s3-box-lcd35"; }
    const char* AudioProfile() const override { return "esp32s3-box-24k"; }
    bool SupportsFullDuplex() const override { return true; }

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

    void PersistRotation(bool rotated) override { SaveRotationNvs(rotated); }
    bool HasBattery() const override { return power_ != nullptr && power_->HasValidReading(); }
    uint8_t GetBatteryLevel() const override { return power_ ? power_->GetBatteryLevel() : 0; }
    bool IsCharging() const override { return power_ && power_->IsCharging(); }

private:
    void InitI2c() {
        i2c_master_bus_config_t cfg = {};
        cfg.i2c_port = static_cast<i2c_port_t>(1);
        cfg.sda_io_num = chd_pins::kI2cSda;
        cfg.scl_io_num = chd_pins::kI2cScl;
        cfg.clk_source = I2C_CLK_SRC_DEFAULT;
        cfg.glitch_ignore_cnt = 7;
        cfg.flags.enable_internal_pullup = 1;
        ESP_ERROR_CHECK(i2c_new_master_bus(&cfg, &i2c_bus_));
        RegisterSharedI2cBus(i2c_bus_);

        char found[128] = {};
        size_t pos = 0;
        int count = 0;
        for (uint8_t addr = 0x08; addr <= 0x77; ++addr) {
            if (i2c_master_probe(i2c_bus_, addr, 20) == ESP_OK) {
                ++count;
                const int n = std::snprintf(found + pos, sizeof(found) - pos, " 0x%02X", addr);
                if (n > 0 && pos + static_cast<size_t>(n) < sizeof(found)) {
                    pos += static_cast<size_t>(n);
                }
            }
        }
        ESP_LOGI(kTag, "I2C1 scan (%d device(s)):%s", count, count > 0 ? found : " (none)");
    }

    void InitDisplayAndTouch() {
        SpiLcdConfig lcd = {};
        lcd.spi_host = SPI3_HOST;
        lcd.mosi_gpio = chd_pins::kLcdMosi;
        lcd.clk_gpio = chd_pins::kLcdClk;
        lcd.cs_gpio = chd_pins::kLcdCs;
        lcd.dc_gpio = chd_pins::kLcdDc;
        lcd.rst_gpio = chd_pins::kLcdRst;
        lcd.backlight_gpio = chd_pins::kLcdBacklight;
        lcd.backlight_invert = false;
        lcd.spi_mode = 0;
        lcd.pclk_hz = 40 * 1000 * 1000;
        lcd.width = chd_pins::kLcdWidth;
        lcd.height = chd_pins::kLcdHeight;
        lcd.swap_xy = true;
        lcd.mirror_x = false;
        lcd.mirror_y = false;
        lcd.invert_color = true;
        lcd.rgb_order = LCD_RGB_ELEMENT_ORDER_BGR;

        panel_ = std::make_unique<SpiLcdPanel>();
        if (panel_->Init(lcd)) {
            display_ = std::make_unique<PhaseBDisplay>(panel_.get());
            display_->Init();
            display_->SetOnMuteToggle([this]() {
                if (callbacks_.on_mute_toggle) callbacks_.on_mute_toggle();
            });
            display_->SetOnActionTap([this]() {
                if (callbacks_.on_action_press) callbacks_.on_action_press();
            });
            InitChdTouch(i2c_bus_, panel_->lv_display(), chd_pins::kLcdWidth, chd_pins::kLcdHeight,
                         chd_pins::kTouchInt);
        }
    }

    void PollImuRotation() {
        if (!imu_.ready()) return;
        {
            std::lock_guard<std::mutex> lock(rot_mutex_);
            if (rot_ctrl_.mode() != ScreenRotationMode::kAuto) return;
        }
        if (imu_backoff_ticks_ > 0) {
            --imu_backoff_ticks_;
            return;
        }
        int16_t ax = 0, ay = 0, az = 0;
        if (!imu_.ReadAccelMg(&ax, &ay, &az)) {
            if (++imu_err_streak_ >= 3) {
                imu_err_streak_ = 0;
                imu_backoff_ticks_ = 10;  // 10 x 500 ms = 5 s cooldown
                TryResetSharedI2cBus("imu", imu_.last_err());
            }
            return;
        }
        imu_err_streak_ = 0;
        bool changed = false;
        bool rotated = false;
        {
            std::lock_guard<std::mutex> lock(rot_mutex_);
            changed = rot_ctrl_.UpdateAccel(ax, ay, az);
            rotated = rot_ctrl_.rotated_180();
        }
        if (changed && display_) {
            display_->SetRotated180(rotated);
            // Defer blocking Flash NVS write off the LVGL timer task onto app main task.
            if (callbacks_.on_rotation_persist) {
                callbacks_.on_rotation_persist(rotated);
            }
            ESP_LOGI(kTag, "IMU auto-rotated screen -> %d deg", rotated ? 180 : 0);
        }
    }

    static bool LoadRotationNvs(bool default_rot) {
        nvs_handle_t h = 0;
        if (nvs_open("hm_gw", NVS_READONLY, &h) != ESP_OK) {
            return default_rot;
        }
        uint8_t val = default_rot ? 1 : 0;
        nvs_get_u8(h, "rot_180", &val);
        nvs_close(h);
        return val != 0;
    }

    static void SaveRotationNvs(bool rotated) {
        nvs_handle_t h = 0;
        if (nvs_open("hm_gw", NVS_READWRITE, &h) != ESP_OK) {
            return;
        }
        nvs_set_u8(h, "rot_180", rotated ? 1 : 0);
        nvs_commit(h);
        nvs_close(h);
    }

    void InitRotation(bool imu_ok) {
        ScreenRotationController::Config cfg;
        cfg.vertical_axis = GravityAxis::kAxisY;
        cfg.rotated180_when_positive = false;
        cfg.tilt_threshold_mg = 500;
        cfg.debounce_samples = 2;  // 2 x 500 ms = 1 s steady hold
        cfg.default_rotated_180 = LoadRotationNvs(true);

        int16_t ax = 0, ay = 0, az = 0;
        bool have_sample = false;
        if (imu_ok) {
            for (int i = 0; i < 5; ++i) {
                if (imu_.ReadAccelMg(&ax, &ay, &az)) {
                    have_sample = true;
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(15));
            }
        }
        bool initial_rot = true;
        {
            std::lock_guard<std::mutex> lock(rot_mutex_);
            rot_ctrl_ = ScreenRotationController(cfg);
            if (have_sample) rot_ctrl_.SeedFromAccel(ax, ay, az);
            initial_rot = rot_ctrl_.rotated_180();
        }
        ESP_LOGI(kTag, "Rotation init: angle=%d imu=%d sample=%d accel=(%d,%d,%d) mg",
                 initial_rot ? 180 : 0, imu_ok ? 1 : 0, have_sample ? 1 : 0, ax, ay, az);
        if (display_) {
            display_->SetRotated180(initial_rot);
            if (imu_ok) {
                // Runs inside LVGL task timer (never esp_timer!)
                display_->StartRotationTimer(500, [this]() { PollImuRotation(); });
            }
        }
    }

    void InitAudio() {
        codec_ = std::make_unique<BoxAudioCodec>(
            i2c_bus_,
            chd_pins::kAudioSampleRate,
            chd_pins::kI2sMclk,
            chd_pins::kI2sBclk,
            chd_pins::kI2sWs,
            chd_pins::kI2sDout,
            chd_pins::kI2sDin,
            chd_pins::kAudioPaPin,
            ES8311_CODEC_DEFAULT_ADDR,
            ES7210_CODEC_DEFAULT_ADDR,
            true,
            CONFIG_HM_CHD_DEFAULT_VOLUME,
            CONFIG_HM_CHD_DEFAULT_VOLUME);
    }

    void InitPowerManager() {
        PowerManager::Config pcfg;
        pcfg.charging_pin = chd_pins::kBatCharging;
        pcfg.charging_active_low = true;
        pcfg.enable_pullup = true;
        pcfg.adc_unit = ADC_UNIT_1;
        pcfg.adc_channel = ADC_CHANNEL_0;
        pcfg.adc_min = 2040;
        pcfg.adc_max = 2430;
        power_ = std::make_unique<PowerManager>(pcfg);
    }

    void InitBootButton() {
        // Inline iot_button on IO0 (deliberately NEVER SystemReset which disables IO0 ISR).
        button_config_t bcfg = {};
        bcfg.long_press_time = 3000;
        bcfg.short_press_time = 50;
        button_gpio_config_t gcfg = {};
        gcfg.gpio_num = static_cast<int32_t>(chd_pins::kBootButton);
        gcfg.active_level = 0;
        if (iot_button_new_gpio_device(&bcfg, &gcfg, &boot_btn_) == ESP_OK &&
            boot_btn_ != nullptr) {
            iot_button_register_cb(
                boot_btn_, BUTTON_SINGLE_CLICK, nullptr,
                [](void* /*handle*/, void* usr) {
                    auto* self = static_cast<ChdBoxLcd35Board*>(usr);
                    if (self->callbacks_.on_action_press) self->callbacks_.on_action_press();
                },
                this);
            iot_button_register_cb(
                boot_btn_, BUTTON_LONG_PRESS_START, nullptr,
                [](void* /*handle*/, void* usr) {
                    auto* self = static_cast<ChdBoxLcd35Board*>(usr);
                    if (self->callbacks_.on_factory_reset) {
                        self->callbacks_.on_factory_reset();
                    } else {
                        PerformFactoryResetAndReboot();
                    }
                },
                this);
        }
    }

    BoardCallbacks callbacks_;
    i2c_master_bus_handle_t i2c_bus_ = nullptr;
    std::unique_ptr<SpiLcdPanel> panel_;
    std::unique_ptr<PhaseBDisplay> display_;
    std::unique_ptr<BoxAudioCodec> codec_;
    std::unique_ptr<PowerManager> power_;
    Icm42607 imu_;
    uint8_t imu_err_streak_ = 0;
    uint8_t imu_backoff_ticks_ = 0;
    std::mutex rot_mutex_;
    ScreenRotationController rot_ctrl_{ScreenRotationController::Config{}};
    button_handle_t boot_btn_ = nullptr;
};

std::unique_ptr<Board> CreateSelectedBoard() {
    return std::make_unique<ChdBoxLcd35Board>();
}

}  // namespace hm

#endif  // CONFIG_HM_BOARD_CHD_BOX_LCD35
