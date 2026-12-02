// SPDX-License-Identifier: AGPL-3.0-only
// Hardened FT6336 (primary 0x38) + GT911 (fallback) touch driver for CHD 3.5".
// Preserves every verified hardware fix:
//   - transaction_timeout_ms = 50 (prevents infinite LVGL hang on shared I2C1)
//   - TouchCountedRead returns ESP_OK on transient I2C errors (no esp_lvgl_port abort)
//   - 5 s error backoff after 3 consecutive failures
//   - Bus-hang-only atomic shared I2C1 reset (timeout / invalid_state only, 5 s cooldown)
//   - D2/D3 stuck phantom filter + 3 s boot tap guard

#ifndef HM_LVGL_UI_TOUCH_FT6336_H_
#define HM_LVGL_UI_TOUCH_FT6336_H_

#include <cstdint>
#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <lvgl.h>

namespace hm {

// Shared bus-hang-only I2C1 reset helper (also called by ICM-42607 IMU poll).
void RegisterSharedI2cBus(i2c_master_bus_handle_t bus);
void TryResetSharedI2cBus(const char* source, esp_err_t err);

// Returns true when within the 3 s post-init tap boot guard window.
bool IsInTouchBootGuard();

// Initializes FT6336 (0x38) with GT911 fallback on the shared I2C1 bus and
// attaches LVGL indev with coordinate mapping + D2/D3 phantom filtering.
bool InitChdTouch(i2c_master_bus_handle_t bus, lv_display_t* disp,
                  uint16_t width, uint16_t height, gpio_num_t int_gpio);

}  // namespace hm

#endif  // HM_LVGL_UI_TOUCH_FT6336_H_
