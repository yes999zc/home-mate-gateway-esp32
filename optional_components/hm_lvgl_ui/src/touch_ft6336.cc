// SPDX-License-Identifier: AGPL-3.0-only
// Native hardened FT6336 touch driver + shared I2C1 bus-hang recovery.

#include "touch_ft6336.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_touch.h>
#include <esp_log.h>
#include <esp_lvgl_port.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mutex>

namespace hm {

namespace {
constexpr const char* kTag = "HM_TOUCH";
constexpr uint8_t kFt6336I2cAddr = 0x38;
constexpr uint8_t kFt6336RegDeviceMode = 0x00;
constexpr uint8_t kFt6336RegTdStatus = 0x02;
constexpr uint8_t kFt6336RegThgroup = 0x80;
constexpr uint8_t kFt6336RegChipId = 0xA3;
constexpr uint8_t kFt6336RegGMode = 0xA4;
constexpr uint8_t kFt6336RegVendorId = 0xA8;
constexpr uint32_t kTapBootGuardMs = 3000;

static i2c_master_bus_handle_t s_shared_i2c_bus = nullptr;
static std::atomic<int64_t> s_i2c_last_reset_us{0};
static std::mutex s_shared_i2c1_mutex;
static std::atomic<int> s_i2c1_poll_pause_depth{0};

static TouchPhantomFilter s_filter;
static uint32_t s_touch_ready_ms = 0;
static int64_t s_touch_backoff_until_us = 0;
static int64_t s_touch_last_err_log_us = 0;
static uint32_t s_touch_err_streak = 0;
static uint8_t s_prev_locked_notches = 0;

static esp_err_t Ft6336ReadData(esp_lcd_touch_handle_t tp) {
    if (tp == nullptr || tp->io == nullptr) {
        return ESP_OK;
    }
    const int64_t now_us = esp_timer_get_time();
    if (s_touch_backoff_until_us > 0 && now_us < s_touch_backoff_until_us) {
        portENTER_CRITICAL(&tp->data.lock);
        tp->data.points = 0;
        portEXIT_CRITICAL(&tp->data.lock);
        return ESP_OK;
    }

    uint8_t reg_buf[13] = {};
    esp_err_t err = ESP_OK;
    {
        SharedI2c1PollGuard i2c_guard;
        if (!i2c_guard.acquired()) {
            // Camera init/deinit or another I2C1 owner holds the bus: skip cleanly
            // without blocking LVGL or bumping touch error/reset counters.
            portENTER_CRITICAL(&tp->data.lock);
            tp->data.points = 0;
            portEXIT_CRITICAL(&tp->data.lock);
            return ESP_OK;
        }
        err = esp_lcd_panel_io_rx_param(tp->io, kFt6336RegTdStatus, reg_buf, sizeof(reg_buf));
    }
    if (err != ESP_OK) {
        portENTER_CRITICAL(&tp->data.lock);
        tp->data.points = 0;
        portEXIT_CRITICAL(&tp->data.lock);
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

    const uint32_t now_ms = lv_tick_get();
    if (s_touch_ready_ms == 0) {
        s_touch_ready_ms = now_ms;
    }

    RawTouchPoint raw_pts[2];
    const uint8_t raw_n = ParseFt6336Registers(reg_buf, raw_pts);

    MappedTouchPoint out_pts[CONFIG_ESP_LCD_TOUCH_MAX_POINTS];
    const uint8_t max_out = std::min<uint8_t>(2, CONFIG_ESP_LCD_TOUCH_MAX_POINTS);
    const uint8_t kept = s_filter.Filter(raw_pts, raw_n, now_ms, out_pts, max_out);

    const TouchFilterStats st = s_filter.stats();
    if (st.locked_notches != s_prev_locked_notches) {
        if (st.locked_notches > s_prev_locked_notches) {
            ESP_LOGW(kTag, "FT6336 phantom notch locked at (%u,%u) (notches=%u)",
                     st.primary_notch_x, st.primary_notch_y, st.locked_notches);
        } else {
            ESP_LOGI(kTag, "FT6336 phantom notch cleared (notches=%u)", st.locked_notches);
        }
        s_prev_locked_notches = st.locked_notches;
    }

    portENTER_CRITICAL(&tp->data.lock);
    tp->data.points = kept;
    for (uint8_t i = 0; i < kept; ++i) {
        tp->data.coords[i].track_id = out_pts[i].track_id;
        tp->data.coords[i].x = out_pts[i].x;
        tp->data.coords[i].y = out_pts[i].y;
        tp->data.coords[i].strength = 0;
    }
    portEXIT_CRITICAL(&tp->data.lock);
    return ESP_OK;
}

static bool Ft6336GetXy(esp_lcd_touch_handle_t tp, uint16_t* x, uint16_t* y, uint16_t* strength,
                        uint8_t* point_num, uint8_t max_point_num) {
    if (tp == nullptr || x == nullptr || y == nullptr || point_num == nullptr || max_point_num == 0) {
        return false;
    }
    portENTER_CRITICAL(&tp->data.lock);
    const uint8_t n = std::min<uint8_t>(tp->data.points, max_point_num);
    *point_num = n;
    for (uint8_t i = 0; i < n; ++i) {
        x[i] = tp->data.coords[i].x;
        y[i] = tp->data.coords[i].y;
        if (strength != nullptr) {
            strength[i] = tp->data.coords[i].strength;
        }
    }
    tp->data.points = 0;
    portEXIT_CRITICAL(&tp->data.lock);
    return n > 0;
}

static esp_err_t Ft6336GetTrackId(esp_lcd_touch_handle_t tp, uint8_t* track_id,
                                  uint8_t max_point_num) {
    if (tp == nullptr || track_id == nullptr || max_point_num == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    portENTER_CRITICAL(&tp->data.lock);
    const uint8_t n = std::min<uint8_t>(max_point_num, CONFIG_ESP_LCD_TOUCH_MAX_POINTS);
    for (uint8_t i = 0; i < n; ++i) {
        track_id[i] = tp->data.coords[i].track_id;
    }
    portEXIT_CRITICAL(&tp->data.lock);
    return ESP_OK;
}

static esp_err_t Ft6336Del(esp_lcd_touch_handle_t tp) {
    if (tp == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    std::free(tp);
    return ESP_OK;
}
}  // namespace

SharedI2c1PollPauseGuard::SharedI2c1PollPauseGuard() {
    s_i2c1_poll_pause_depth.fetch_add(1, std::memory_order_acq_rel);
    // Drain barrier: wait for any in-flight FT6336/IMU/reset transaction to finish.
    std::lock_guard<std::mutex> drain(s_shared_i2c1_mutex);
}

SharedI2c1PollPauseGuard::~SharedI2c1PollPauseGuard() {
    s_i2c1_poll_pause_depth.fetch_sub(1, std::memory_order_acq_rel);
}

SharedI2c1PollGuard::SharedI2c1PollGuard() {
    if (s_i2c1_poll_pause_depth.load(std::memory_order_acquire) > 0) {
        return;
    }
    if (!s_shared_i2c1_mutex.try_lock()) {
        return;
    }
    // Re-check after locking so a pause starting concurrently always drains cleanly.
    if (s_i2c1_poll_pause_depth.load(std::memory_order_acquire) > 0) {
        s_shared_i2c1_mutex.unlock();
        return;
    }
    acquired_ = true;
}

SharedI2c1PollGuard::~SharedI2c1PollGuard() {
    if (acquired_) {
        s_shared_i2c1_mutex.unlock();
    }
}

SharedI2c1AccessGuard::SharedI2c1AccessGuard() {
    s_shared_i2c1_mutex.lock();
}

SharedI2c1AccessGuard::~SharedI2c1AccessGuard() {
    s_shared_i2c1_mutex.unlock();
}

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
    // Never reset shared I2C1 while camera init/deinit or another I2C1 transaction is active.
    SharedI2c1PollGuard i2c_guard;
    if (!i2c_guard.acquired()) {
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

TouchFilterStats GetTouchFilterStats() {
    return s_filter.stats();
}

bool InitChdTouch(i2c_master_bus_handle_t bus, lv_display_t* disp,
                  uint16_t width, uint16_t height, gpio_num_t int_gpio) {
    if (bus == nullptr || disp == nullptr) {
        return false;
    }
    RegisterSharedI2cBus(bus);

    TouchMapConfig map_cfg;
    map_cfg.disp_w = width;
    map_cfg.disp_h = height;
    map_cfg.swap_xy = true;
    map_cfg.mirror_x = false;
    map_cfg.mirror_y = true;
    map_cfg.cal_x_min = 0;
    map_cfg.cal_x_max = 0;
    map_cfg.cal_y_min = 44;
    map_cfg.cal_y_max = 306;
    s_filter.Reset();
    s_filter.SetMapConfig(map_cfg);
    s_prev_locked_notches = 0;

    // Cold-boot probe for FT6336 at 0x38 (up to 1 s).
    bool ft_ready = false;
    for (int attempt = 0; attempt < 10 && !ft_ready; ++attempt) {
        ft_ready = (i2c_master_probe(bus, kFt6336I2cAddr, 50) == ESP_OK);
        if (!ft_ready) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }

    if (ft_ready) {
        esp_lcd_panel_io_i2c_config_t io_cfg = {};
        io_cfg.dev_addr = kFt6336I2cAddr;
        io_cfg.control_phase_bytes = 1;
        io_cfg.dc_bit_offset = 0;
        io_cfg.lcd_cmd_bits = 8;
        io_cfg.flags.disable_control_phase = 1;
        io_cfg.scl_speed_hz = 400 * 1000;
        io_cfg.transaction_timeout_ms = 50;  // Mandatory: never infinite wait!

        esp_lcd_panel_io_handle_t io = nullptr;
        if (esp_lcd_new_panel_io_i2c(bus, &io_cfg, &io) == ESP_OK && io != nullptr) {
            // Preserve FT6336 factory calibration registers (do NOT clobber 0x80..0x89
            // with FT5x06 defaults!). Only ensure WORKING mode (0x00) if booted in MONITOR.
            uint8_t mode = 0xFF;
            if (esp_lcd_panel_io_rx_param(io, kFt6336RegDeviceMode, &mode, 1) == ESP_OK &&
                (mode & 0x07) != 0) {
                uint8_t working = 0x00;
                esp_lcd_panel_io_tx_param(io, kFt6336RegDeviceMode, &working, 1);
                vTaskDelay(pdMS_TO_TICKS(50));
            }
            uint8_t chip_id = 0, vendor_id = 0, thgroup = 0, g_mode = 0;
            (void)esp_lcd_panel_io_rx_param(io, kFt6336RegChipId, &chip_id, 1);
            (void)esp_lcd_panel_io_rx_param(io, kFt6336RegVendorId, &vendor_id, 1);
            (void)esp_lcd_panel_io_rx_param(io, kFt6336RegThgroup, &thgroup, 1);
            (void)esp_lcd_panel_io_rx_param(io, kFt6336RegGMode, &g_mode, 1);

            if (int_gpio != GPIO_NUM_NC) {
                gpio_config_t int_cfg = {};
                int_cfg.pin_bit_mask = 1ULL << static_cast<uint32_t>(int_gpio);
                int_cfg.mode = GPIO_MODE_INPUT;
                int_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
                gpio_config(&int_cfg);
            }

            auto* tp = static_cast<esp_lcd_touch_handle_t>(
                std::calloc(1, sizeof(struct esp_lcd_touch_s)));
            if (tp != nullptr) {
                tp->io = io;
                tp->config.x_max = width;
                tp->config.y_max = height;
                tp->config.rst_gpio_num = GPIO_NUM_NC;
                tp->config.int_gpio_num = GPIO_NUM_NC;
                tp->data.lock = portMUX_INITIALIZER_UNLOCKED;
                tp->read_data = Ft6336ReadData;
                tp->get_xy = Ft6336GetXy;
                tp->get_track_id = Ft6336GetTrackId;
                tp->del = Ft6336Del;

                lvgl_port_touch_cfg_t lcfg = {};
                lcfg.disp = disp;
                lcfg.handle = tp;
                if (lv_indev_t* indev = lvgl_port_add_touch(&lcfg); indev != nullptr) {
                    // Poll FT6336 at ~80 Hz (12 ms) instead of LVGL's 33 ms default so quick
                    // horizontal page-turn flicks always capture multiple contact points.
                    lvgl_port_lock(0);
                    if (lv_timer_t* read_timer = lv_indev_get_read_timer(indev);
                        read_timer != nullptr) {
                        lv_timer_set_period(read_timer, 12);
                    }
                    lvgl_port_unlock();
                    ESP_LOGI(kTag,
                             "Native FT6336 ready (%ux%u, chip=0x%02X vendor=0x%02X th=0x%02X "
                             "gmode=0x%02X, poll=12ms, track_id filter on)",
                             width, height, chip_id, vendor_id, thgroup, g_mode);
                    return true;
                }
                std::free(tp);
            }
            esp_lcd_panel_io_del(io);
        }
    }

    ESP_LOGW(kTag, "FT6336 not ready; booting without touch (BOOT button & voice active)");
    return false;
}

}  // namespace hm
