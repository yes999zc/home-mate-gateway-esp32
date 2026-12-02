// SPDX-License-Identifier: AGPL-3.0-only
// Hardened FT6336 / GT911 touch driver + shared I2C1 bus-hang recovery.

#include "touch_ft6336.h"

#include <atomic>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_touch_ft5x06.h>
#include <esp_lcd_touch_gt911.h>
#include <esp_log.h>
#include <esp_lvgl_port.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace hm {

namespace {
constexpr const char* kTag = "HM_TOUCH";
constexpr uint32_t kTapBootGuardMs = 3000;
constexpr uint32_t kPointStaleMs = 2000;
constexpr uint32_t kPointStaleForceMs = 2500;
constexpr int32_t kPointStalePx = 30;
constexpr bool kTouchSwapXy = true;
constexpr bool kTouchMirrorX = false;
constexpr bool kTouchMirrorY = true;

struct PointTrack {
    bool seen = false;
    uint16_t x = 0;
    uint16_t y = 0;
    uint32_t same_since = 0;
    bool locked = false;
    uint16_t lock_x = 0;
    uint16_t lock_y = 0;
};

static i2c_master_bus_handle_t s_shared_i2c_bus = nullptr;
static std::atomic<int64_t> s_i2c_last_reset_us{0};

static esp_err_t (*s_touch_read_orig)(esp_lcd_touch_handle_t tp) = nullptr;
static lv_indev_t* s_touch_indev = nullptr;
static uint16_t s_disp_w = 480;
static uint16_t s_disp_h = 320;
static uint32_t s_touch_ready_ms = 0;
static int64_t s_touch_backoff_until_us = 0;
static int64_t s_touch_last_err_log_us = 0;
static uint32_t s_touch_err_streak = 0;
static PointTrack s_tracks[CONFIG_ESP_LCD_TOUCH_MAX_POINTS] = {};

void TouchMapRawToDisplay(uint16_t raw_x, uint16_t raw_y, uint16_t* out_x, uint16_t* out_y) {
    uint16_t mx = kTouchSwapXy ? raw_y : raw_x;
    uint16_t my = kTouchSwapXy ? raw_x : raw_y;
    if (kTouchMirrorX) {
        mx = static_cast<uint16_t>((s_disp_w - 1) - mx);
    }
    if (kTouchMirrorY) {
        my = static_cast<uint16_t>((s_disp_h - 1) - my);
    }
    *out_x = mx;
    *out_y = my;
}

void TouchPointFilter(esp_lcd_touch_handle_t tp) {
    const uint32_t now = lv_tick_get();
    if (s_touch_ready_ms == 0) {
        s_touch_ready_ms = now;
    }
    const uint8_t raw_points = tp->data.points;
    uint8_t kept = 0;

    for (uint8_t i = raw_points; i < CONFIG_ESP_LCD_TOUCH_MAX_POINTS; ++i) {
        s_tracks[i].seen = false;
    }

    for (uint8_t i = 0; i < raw_points && i < CONFIG_ESP_LCD_TOUCH_MAX_POINTS; ++i) {
        uint16_t mx = 0;
        uint16_t my = 0;
        TouchMapRawToDisplay(tp->data.coords[i].x, tp->data.coords[i].y, &mx, &my);
        const bool in_bounds = (mx < s_disp_w) && (my < s_disp_h);

        PointTrack& tr = s_tracks[i];
        const bool first = !tr.seen;
        const bool moved = (mx > tr.x + kPointStalePx) || (mx + kPointStalePx < tr.x) ||
                           (my > tr.y + kPointStalePx) || (my + kPointStalePx < tr.y);
        if (first || moved) {
            tr.x = mx;
            tr.y = my;
            tr.same_since = now;
        }
        tr.seen = true;

        const bool far_from_lock =
            tr.locked &&
            ((mx > tr.lock_x + kPointStalePx) || (mx + kPointStalePx < tr.lock_x) ||
             (my > tr.lock_y + kPointStalePx) || (my + kPointStalePx < tr.lock_y));
        if (tr.locked && (first || far_from_lock)) {
            tr.locked = false;
            tr.x = mx;
            tr.y = my;
            tr.same_since = now;
        }

        const bool stale_too_long = (now - tr.same_since) >= kPointStaleForceMs;
        bool accept = true;
        if (!in_bounds || tr.locked) {
            accept = false;
        } else if (stale_too_long && (now - tr.same_since) >= kPointStaleMs) {
            accept = false;
            tr.locked = true;
            tr.lock_x = mx;
            tr.lock_y = my;
            if (s_touch_indev != nullptr) {
                lv_indev_wait_release(s_touch_indev);
            }
            ESP_LOGW(kTag, "D3 phantom contact force-released at (%u,%u)", mx, my);
        }

        if (accept) {
            tp->data.coords[kept] = tp->data.coords[i];
            tp->data.coords[kept].x = mx;
            tp->data.coords[kept].y = my;
            ++kept;
        }
    }
    tp->data.points = kept;
}

esp_err_t TouchCountedRead(esp_lcd_touch_handle_t tp) {
    const int64_t now_us = esp_timer_get_time();
    if (s_touch_backoff_until_us > 0 && now_us < s_touch_backoff_until_us) {
        if (tp != nullptr) tp->data.points = 0;
        return ESP_OK;
    }
    const esp_err_t err =
        (s_touch_read_orig != nullptr) ? s_touch_read_orig(tp) : ESP_ERR_INVALID_STATE;
    if (err != ESP_OK) {
        if (tp != nullptr) tp->data.points = 0;
        if (++s_touch_err_streak >= 3) {
            s_touch_err_streak = 0;
            s_touch_backoff_until_us = now_us + 5 * 1000 * 1000;
            TryResetSharedI2cBus("touch", err);
        }
        if (now_us - s_touch_last_err_log_us > 5 * 1000 * 1000) {
            s_touch_last_err_log_us = now_us;
            ESP_LOGW(kTag, "Touch read failed (%s): reporting 0 points", esp_err_to_name(err));
        }
        return ESP_OK;  // Never trigger esp_lvgl_port_touch ESP_ERROR_CHECK reboot!
    }
    s_touch_err_streak = 0;
    s_touch_backoff_until_us = 0;
    TouchPointFilter(tp);
    return ESP_OK;
}
}  // namespace

void RegisterSharedI2cBus(i2c_master_bus_handle_t bus) {
    s_shared_i2c_bus = bus;
}

void TryResetSharedI2cBus(const char* source, esp_err_t err) {
    if (s_shared_i2c_bus == nullptr) {
        return;
    }
    // Reset shared I2C1 ONLY on actual bus-hang errors, never on single-slave NACK.
    if (err != ESP_ERR_TIMEOUT && err != ESP_ERR_INVALID_STATE) {
        return;
    }
    const int64_t now_us = esp_timer_get_time();
    int64_t prev_us = s_i2c_last_reset_us.load(std::memory_order_relaxed);
    if (now_us - prev_us < 5 * 1000 * 1000) {
        return;
    }
    if (!s_i2c_last_reset_us.compare_exchange_strong(prev_us, now_us,
                                                     std::memory_order_acq_rel)) {
        return;
    }
    const esp_err_t rerr = i2c_master_bus_reset(s_shared_i2c_bus);
    ESP_LOGW("HM_I2C", "Shared I2C1 bus reset (%s, err=%s) -> %s",
             source, esp_err_to_name(err), esp_err_to_name(rerr));
}

bool IsInTouchBootGuard() {
    return lv_tick_elaps(s_touch_ready_ms) < kTapBootGuardMs;
}

bool InitChdTouch(i2c_master_bus_handle_t bus, lv_display_t* disp,
                  uint16_t width, uint16_t height, gpio_num_t int_gpio) {
    if (bus == nullptr || disp == nullptr) {
        return false;
    }
    RegisterSharedI2cBus(bus);
    s_disp_w = width;
    s_disp_h = height;

    // Cold-boot probe for FT6336 at 0x38 (up to 1 s).
    bool ft_ready = false;
    for (int attempt = 0; attempt < 10 && !ft_ready; ++attempt) {
        ft_ready = (i2c_master_probe(bus, ESP_LCD_TOUCH_IO_I2C_FT5x06_ADDRESS, 50) == ESP_OK);
        if (!ft_ready) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }

    if (ft_ready) {
        esp_lcd_panel_io_i2c_config_t io_cfg = {};
        io_cfg.dev_addr = ESP_LCD_TOUCH_IO_I2C_FT5x06_ADDRESS;
        io_cfg.control_phase_bytes = 1;
        io_cfg.dc_bit_offset = 0;
        io_cfg.lcd_cmd_bits = 8;
        io_cfg.flags.disable_control_phase = 1;
        io_cfg.scl_speed_hz = 400 * 1000;
        io_cfg.transaction_timeout_ms = 50;  // Mandatory: never infinite wait!

        esp_lcd_panel_io_handle_t io = nullptr;
        if (esp_lcd_new_panel_io_i2c(bus, &io_cfg, &io) == ESP_OK && io != nullptr) {
            esp_lcd_touch_config_t tp_cfg = {};
            tp_cfg.x_max = width;
            tp_cfg.y_max = height;
            tp_cfg.rst_gpio_num = GPIO_NUM_NC;
            tp_cfg.int_gpio_num = GPIO_NUM_NC;

            esp_lcd_touch_handle_t tp = nullptr;
            if (esp_lcd_touch_new_i2c_ft5x06(io, &tp_cfg, &tp) == ESP_OK && tp != nullptr) {
                // Force WORKING mode (0x00) if chip booted in MONITOR mode.
                uint8_t mode = 0xFF;
                if (esp_lcd_panel_io_rx_param(io, 0x00, &mode, 1) == ESP_OK &&
                    (mode & 0x07) != 0) {
                    uint8_t working = 0x00;
                    esp_lcd_panel_io_tx_param(io, 0x00, &working, 1);
                    vTaskDelay(pdMS_TO_TICKS(50));
                }
                if (int_gpio != GPIO_NUM_NC) {
                    gpio_config_t int_cfg = {};
                    int_cfg.pin_bit_mask = 1ULL << static_cast<uint32_t>(int_gpio);
                    int_cfg.mode = GPIO_MODE_INPUT;
                    int_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
                    gpio_config(&int_cfg);
                }
                s_touch_read_orig = tp->read_data;
                tp->read_data = TouchCountedRead;

                lvgl_port_touch_cfg_t lcfg = {};
                lcfg.disp = disp;
                lcfg.handle = tp;
                s_touch_indev = lvgl_port_add_touch(&lcfg);
                if (s_touch_indev != nullptr) {
                    ESP_LOGI(kTag, "FT6336 touch ready (%ux%u, timeout=50ms, D2/D3 filter on)",
                             width, height);
                    return true;
                }
            }
            esp_lcd_panel_io_del(io);
        }
    }

    ESP_LOGW(kTag, "FT6336 not ready; booting without touch (BOOT button & voice active)");
    return false;
}

}  // namespace hm
