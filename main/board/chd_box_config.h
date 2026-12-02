// SPDX-License-Identifier: AGPL-3.0-only
// Verified pinout for CHD-ESP32-S3-BOX 3.5" ST7796 Landscape + ES8311/ES7210 + FT6336 + ICM-42607.

#ifndef HM_BOARD_CHD_BOX_CONFIG_H_
#define HM_BOARD_CHD_BOX_CONFIG_H_

#include <driver/gpio.h>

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

}  // namespace hm::chd_pins

#endif  // HM_BOARD_CHD_BOX_CONFIG_H_
