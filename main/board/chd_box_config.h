// SPDX-License-Identifier: AGPL-3.0-only
// Verified pinout for CHD-ESP32-S3-BOX 3.5" ST7796 Landscape + ES8311/ES7210 + FT6336 + ICM-42607.

#ifndef HM_BOARD_CHD_BOX_CONFIG_H_
#define HM_BOARD_CHD_BOX_CONFIG_H_

#include <driver/gpio.h>
#include <hal/ledc_types.h>

namespace hm::chd_pins {

static constexpr int kAudioSampleRate = 24000;
static constexpr gpio_num_t kI2sMclk = GPIO_NUM_2;
static constexpr gpio_num_t kI2sWs = GPIO_NUM_45;
static constexpr gpio_num_t kI2sBclk = GPIO_NUM_17;
static constexpr gpio_num_t kI2sDin = GPIO_NUM_16;
static constexpr gpio_num_t kI2sDout = GPIO_NUM_15;
static constexpr gpio_num_t kAudioPaPin = GPIO_NUM_46;

static constexpr gpio_num_t kI2cSda = GPIO_NUM_8;
static constexpr gpio_num_t kI2cScl = GPIO_NUM_18;

static constexpr gpio_num_t kBootButton = GPIO_NUM_0;
static constexpr gpio_num_t kTouchInt = GPIO_NUM_3;
static constexpr gpio_num_t kBatCharging = GPIO_NUM_48;

static constexpr gpio_num_t kLcdDc = GPIO_NUM_4;
static constexpr gpio_num_t kLcdCs = GPIO_NUM_5;
static constexpr gpio_num_t kLcdMosi = GPIO_NUM_6;
static constexpr gpio_num_t kLcdClk = GPIO_NUM_7;
static constexpr gpio_num_t kLcdRst = GPIO_NUM_NC;
static constexpr gpio_num_t kLcdBacklight = GPIO_NUM_47;

static constexpr int kLcdWidth = 480;
static constexpr int kLcdHeight = 320;

// DVP Camera pins (SCCB reuses shared I2C1: SDA=GPIO8, SCL=GPIO18;
// XCLK uses LEDC_TIMER_2 / LEDC_CHANNEL_1, isolated from LCD backlight LEDC_TIMER_0 / CH0;
// GPIO1 ADC1_CH0 battery sense and GPIO43/44 UART0 remain untouched).
static constexpr gpio_num_t kCamPwdn = GPIO_NUM_NC;
static constexpr gpio_num_t kCamReset = GPIO_NUM_NC;
static constexpr gpio_num_t kCamXclk = GPIO_NUM_39;
static constexpr gpio_num_t kCamPclk = GPIO_NUM_14;
static constexpr gpio_num_t kCamVsync = GPIO_NUM_42;
static constexpr gpio_num_t kCamHref = GPIO_NUM_41;
static constexpr gpio_num_t kCamD0 = GPIO_NUM_12;
static constexpr gpio_num_t kCamD1 = GPIO_NUM_10;
static constexpr gpio_num_t kCamD2 = GPIO_NUM_9;
static constexpr gpio_num_t kCamD3 = GPIO_NUM_11;
static constexpr gpio_num_t kCamD4 = GPIO_NUM_13;
static constexpr gpio_num_t kCamD5 = GPIO_NUM_21;
static constexpr gpio_num_t kCamD6 = GPIO_NUM_38;
static constexpr gpio_num_t kCamD7 = GPIO_NUM_40;
static constexpr int kCamXclkFreqHz = 16000000;
static constexpr ledc_timer_t kCamLedcTimer = LEDC_TIMER_2;
static constexpr ledc_channel_t kCamLedcChannel = LEDC_CHANNEL_1;
static constexpr int kCamI2cPort = 1;

}  // namespace hm::chd_pins

#endif  // HM_BOARD_CHD_BOX_CONFIG_H_
