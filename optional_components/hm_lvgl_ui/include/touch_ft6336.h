// SPDX-License-Identifier: AGPL-3.0-only
// Native hardened FT6336 (0x38) touch driver for CHD 3.5".
// Preserves every verified hardware fix while avoiding esp_lcd_touch_ft5x06's
// FT5x06 register overwrite and ignored Event Flag bits:
//   - transaction_timeout_ms = 50 (prevents infinite LVGL hang on shared I2C1)
//   - Single 13-byte read of 0x02..0x0E with strict Event Flag + track_id parsing
//   - TouchCountedRead returns ESP_OK on transient I2C errors (no esp_lvgl_port abort)
//   - 5 s error backoff after 3 consecutive failures
//   - Bus-hang-only atomic shared I2C1 reset (timeout / invalid_state only, 5 s cooldown)
//   - Track-ID-keyed adaptive phantom notch filter + 3 s boot tap guard

#ifndef HM_LVGL_UI_TOUCH_FT6336_H_
#define HM_LVGL_UI_TOUCH_FT6336_H_

#include <cstdint>
#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <lvgl.h>

#include "ui/touch_filter.h"

namespace hm {

// Shared bus-hang-only I2C1 reset helper (also called by ICM-42607 IMU poll).
void RegisterSharedI2cBus(i2c_master_bus_handle_t bus);
void TryResetSharedI2cBus(const char* source, esp_err_t err);

// Cross-task shared I2C1 coordination guards (P1-1):
//   - SharedI2c1PollPauseGuard: held by ChdCamera during active init/capture/deinit so
//     FT6336, ICM-42607 IMU polling, and TryResetSharedI2cBus skip cleanly without blocking LVGL.
//   - SharedI2c1PollGuard: non-blocking try-lock used by LVGL timers (touch / IMU / reset).
//   - SharedI2c1AccessGuard: blocking lock serializing camera SCCB/init/deinit and codec I2C ops.
class SharedI2c1PollPauseGuard {
public:
    SharedI2c1PollPauseGuard();
    ~SharedI2c1PollPauseGuard();
    SharedI2c1PollPauseGuard(const SharedI2c1PollPauseGuard&) = delete;
    SharedI2c1PollPauseGuard& operator=(const SharedI2c1PollPauseGuard&) = delete;
};

class SharedI2c1PollGuard {
public:
    SharedI2c1PollGuard();
    ~SharedI2c1PollGuard();
    SharedI2c1PollGuard(const SharedI2c1PollGuard&) = delete;
    SharedI2c1PollGuard& operator=(const SharedI2c1PollGuard&) = delete;
    bool acquired() const { return acquired_; }

private:
    bool acquired_ = false;
};

class SharedI2c1AccessGuard {
public:
    SharedI2c1AccessGuard();
    ~SharedI2c1AccessGuard();
    SharedI2c1AccessGuard(const SharedI2c1AccessGuard&) = delete;
    SharedI2c1AccessGuard& operator=(const SharedI2c1AccessGuard&) = delete;
};

// Returns true when within the 3 s post-init tap boot guard window.
bool IsInTouchBootGuard();

// Snapshot of adaptive phantom filter diagnostics (for Screen 5 diagnostics drawer).
TouchFilterStats GetTouchFilterStats();

// Initializes native FT6336 (0x38) on the shared I2C1 bus and attaches LVGL indev
// with coordinate mapping + track_id phantom filtering.
bool InitChdTouch(i2c_master_bus_handle_t bus, lv_display_t* disp,
                  uint16_t width, uint16_t height, gpio_num_t int_gpio);

}  // namespace hm

#endif  // HM_LVGL_UI_TOUCH_FT6336_H_
