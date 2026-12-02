// SPDX-License-Identifier: AGPL-3.0-only
// SPI LCD + LVGL 9 port + PWM backlight wrapper (19.2 KB internal DMA strip,
// PSRAM TLSF pool, recursive LVGL lock guard — never acquire from esp_timer!).

#ifndef HM_LVGL_UI_SPI_LCD_PANEL_H_
#define HM_LVGL_UI_SPI_LCD_PANEL_H_

#include <cstdint>
#include <driver/gpio.h>
#include <driver/spi_common.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lvgl_port.h>
#include <lvgl.h>

namespace hm {

struct SpiLcdConfig {
    spi_host_device_t spi_host = SPI3_HOST;
    gpio_num_t mosi_gpio = GPIO_NUM_NC;
    gpio_num_t clk_gpio = GPIO_NUM_NC;
    gpio_num_t cs_gpio = GPIO_NUM_NC;
    gpio_num_t dc_gpio = GPIO_NUM_NC;
    gpio_num_t rst_gpio = GPIO_NUM_NC;
    gpio_num_t backlight_gpio = GPIO_NUM_NC;
    bool backlight_invert = false;
    int spi_mode = 0;
    int pclk_hz = 40 * 1000 * 1000;
    int width = 480;
    int height = 320;
    bool swap_xy = true;
    bool mirror_x = false;
    bool mirror_y = false;
    bool invert_color = true;
    lcd_rgb_element_order_t rgb_order = LCD_RGB_ELEMENT_ORDER_BGR;
};

class DisplayLockGuard {
public:
    explicit DisplayLockGuard(uint32_t timeout_ms = 2000) {
        locked_ = lvgl_port_lock(timeout_ms);
    }
    ~DisplayLockGuard() {
        if (locked_) {
            lvgl_port_unlock();
        }
    }
    explicit operator bool() const { return locked_; }

private:
    bool locked_ = false;
};

class SpiLcdPanel {
public:
    SpiLcdPanel() = default;
    ~SpiLcdPanel();

    bool Init(const SpiLcdConfig& cfg);
    void SetBrightness(int percent);
    int Brightness() const { return brightness_; }

    lv_display_t* lv_display() const { return lv_disp_; }
    esp_lcd_panel_handle_t panel() const { return panel_; }
    int width() const { return width_; }
    int height() const { return height_; }

private:
    void InitBacklight(gpio_num_t pin, bool invert);

    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    lv_display_t* lv_disp_ = nullptr;
    gpio_num_t bl_pin_ = GPIO_NUM_NC;
    bool bl_invert_ = false;
    int brightness_ = 85;
    int width_ = 0;
    int height_ = 0;
};

}  // namespace hm

#endif  // HM_LVGL_UI_SPI_LCD_PANEL_H_
