// SPDX-License-Identifier: AGPL-3.0-only
// SPI LCD + LVGL 9 port + PWM backlight implementation.

#include "spi_lcd_panel.h"

#include <algorithm>
#include <driver/ledc.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_log.h>

namespace hm {

namespace {
constexpr const char* kTag = "HM_LCD";
}  // namespace

SpiLcdPanel::~SpiLcdPanel() {
    if (lv_disp_ != nullptr) {
        lvgl_port_remove_disp(lv_disp_);
        lv_disp_ = nullptr;
    }
    if (panel_ != nullptr) {
        esp_lcd_panel_del(panel_);
        panel_ = nullptr;
    }
    if (panel_io_ != nullptr) {
        esp_lcd_panel_io_del(panel_io_);
        panel_io_ = nullptr;
    }
}

void SpiLcdPanel::InitBacklight(gpio_num_t pin, bool invert) {
    bl_pin_ = pin;
    bl_invert_ = invert;
    if (pin == GPIO_NUM_NC) {
        return;
    }
    ledc_timer_config_t timer_cfg = {};
    timer_cfg.speed_mode = LEDC_LOW_SPEED_MODE;
    timer_cfg.duty_resolution = LEDC_TIMER_10_BIT;
    timer_cfg.timer_num = LEDC_TIMER_0;
    timer_cfg.freq_hz = 20000;
    timer_cfg.clk_cfg = LEDC_AUTO_CLK;
    ledc_timer_config(&timer_cfg);

    ledc_channel_config_t ch_cfg = {};
    ch_cfg.gpio_num = pin;
    ch_cfg.speed_mode = LEDC_LOW_SPEED_MODE;
    ch_cfg.channel = LEDC_CHANNEL_0;
    ch_cfg.timer_sel = LEDC_TIMER_0;
    ch_cfg.duty = 0;
    ch_cfg.hpoint = 0;
    ch_cfg.flags.output_invert = invert ? 1 : 0;
    ledc_channel_config(&ch_cfg);
    SetBrightness(85);
}

void SpiLcdPanel::SetBrightness(int percent) {
    brightness_ = std::clamp(percent, 0, 100);
    if (bl_pin_ == GPIO_NUM_NC) {
        return;
    }
    const uint32_t duty = (static_cast<uint32_t>(brightness_) * 1023U) / 100U;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

bool SpiLcdPanel::Init(const SpiLcdConfig& cfg) {
    width_ = cfg.width;
    height_ = cfg.height;

    spi_bus_config_t buscfg = {};
    buscfg.mosi_io_num = cfg.mosi_gpio;
    buscfg.miso_io_num = GPIO_NUM_NC;
    buscfg.sclk_io_num = cfg.clk_gpio;
    buscfg.quadwp_io_num = GPIO_NUM_NC;
    buscfg.quadhd_io_num = GPIO_NUM_NC;
    // 20-line DMA strip keeps internal SRAM usage <= 19.2 KB for 480x320.
    buscfg.max_transfer_sz = cfg.width * 20 * sizeof(uint16_t);
    ESP_ERROR_CHECK(spi_bus_initialize(cfg.spi_host, &buscfg, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t io_cfg = {};
    io_cfg.cs_gpio_num = cfg.cs_gpio;
    io_cfg.dc_gpio_num = cfg.dc_gpio;
    io_cfg.spi_mode = cfg.spi_mode;
    io_cfg.pclk_hz = static_cast<unsigned int>(cfg.pclk_hz);
    io_cfg.trans_queue_depth = 10;
    io_cfg.lcd_cmd_bits = 8;
    io_cfg.lcd_param_bits = 8;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(cfg.spi_host, &io_cfg, &panel_io_));

    // Both CHD 3.5" ST7796 and CubeBox 1.54" ST7789 initialize cleanly with IDF's
    // built-in esp_lcd_new_panel_st7789 driver.
    esp_lcd_panel_dev_config_t panel_cfg = {};
    panel_cfg.reset_gpio_num = cfg.rst_gpio;
    panel_cfg.rgb_ele_order = cfg.rgb_order;
    panel_cfg.bits_per_pixel = 16;
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panel_io_, &panel_cfg, &panel_));

    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel_));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel_, cfg.invert_color));
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel_, cfg.swap_xy));
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel_, cfg.mirror_x, cfg.mirror_y));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_, true));

    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    port_cfg.task_priority = 4;
    // 16 KB stack gives ample headroom for LVGL 9.5 draw + lodepng RGBA decode + cbin font + logging.
    port_cfg.task_stack = 16384;
    port_cfg.task_affinity = 1;
    port_cfg.timer_period_ms = 10;
    ESP_ERROR_CHECK(lvgl_port_init(&port_cfg));

    lvgl_port_display_cfg_t disp_cfg = {};
    disp_cfg.io_handle = panel_io_;
    disp_cfg.panel_handle = panel_;
    disp_cfg.buffer_size = static_cast<uint32_t>(cfg.width * 20);  // 19.2 KB internal DMA strip
    disp_cfg.double_buffer = false;
    disp_cfg.hres = static_cast<uint32_t>(cfg.width);
    disp_cfg.vres = static_cast<uint32_t>(cfg.height);
    disp_cfg.monochrome = false;
    disp_cfg.color_format = LV_COLOR_FORMAT_RGB565;
    disp_cfg.rotation.swap_xy = cfg.swap_xy;
    disp_cfg.rotation.mirror_x = cfg.mirror_x;
    disp_cfg.rotation.mirror_y = cfg.mirror_y;
    disp_cfg.flags.buff_dma = true;
    disp_cfg.flags.swap_bytes = true;

    lv_disp_ = lvgl_port_add_disp(&disp_cfg);
    if (lv_disp_ == nullptr) {
        ESP_LOGE(kTag, "lvgl_port_add_disp failed");
        return false;
    }

    InitBacklight(cfg.backlight_gpio, cfg.backlight_invert);
    ESP_LOGI(kTag, "SPI LCD + LVGL 9 ready (%dx%d, strip=%u px)",
             cfg.width, cfg.height, static_cast<unsigned>(disp_cfg.buffer_size));
    return true;
}

}  // namespace hm
