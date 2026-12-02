// SPDX-License-Identifier: AGPL-3.0-only
// CHD-ESP32-S3-BOX ES8311 DAC + ES7210 TDM ADC ([MIC1, MIC3_REF]) codec driver.
// Hardware invariants preserved:
//   - Fixed 24 kHz full-duplex I2S0 (never reconfig clock or disable TX while RX runs)
//   - Zero runtime ESP_ERROR_CHECK on shared I2C1 (retry once on ESP_ERR_TIMEOUT)
//   - Default volume capped at CONFIG_HM_CHD_DEFAULT_VOLUME (<= 65)

#ifndef HM_BOARD_BOX_AUDIO_CODEC_H_
#define HM_BOARD_BOX_AUDIO_CODEC_H_

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <driver/i2s_std.h>
#include <driver/i2s_tdm.h>
#include <esp_codec_dev.h>
#include <esp_codec_dev_defaults.h>
#include <mutex>

#include "board/audio_codec.h"

namespace hm {

class BoxAudioCodec : public AudioCodec {
public:
    BoxAudioCodec(i2c_master_bus_handle_t i2c_bus,
                  int sample_rate,
                  gpio_num_t mclk,
                  gpio_num_t bclk,
                  gpio_num_t ws,
                  gpio_num_t dout,
                  gpio_num_t din,
                  gpio_num_t pa_pin,
                  uint8_t es8311_addr,
                  uint8_t es7210_addr,
                  bool input_reference = true,
                  int initial_volume = 65,
                  int max_output_volume = 65,
                  float input_gain = 30.0f,
                  int ref_gain_channel = 2,
                  float ref_gain = 24.0f,
                  float pa_voltage = 5.0f);
    ~BoxAudioCodec() override;

    bool IsDuplex() const override { return true; }
    bool HasHardwareReference() const override { return input_reference_; }
    int InputSampleRate() const override { return sample_rate_; }
    int OutputSampleRate() const override { return sample_rate_; }
    int InputChannels() const override { return input_reference_ ? 2 : 1; }

    void EnableInput(bool enable) override;
    void EnableOutput(bool enable) override;
    void SetOutputVolume(int volume) override;

    int Read(int16_t* dest, int samples) override;
    int Write(const int16_t* data, int samples) override;
    void FlushOutput() override;

private:
    void CreateDuplexChannels(gpio_num_t mclk, gpio_num_t bclk, gpio_num_t ws,
                              gpio_num_t dout, gpio_num_t din);

    int sample_rate_ = 24000;
    bool input_reference_ = true;
    int max_output_volume_ = 65;
    float input_gain_ = 30.0f;
    int ref_gain_channel_ = 2;
    float ref_gain_ = 24.0f;

    i2s_chan_handle_t tx_handle_ = nullptr;
    i2s_chan_handle_t rx_handle_ = nullptr;

    const audio_codec_data_if_t* data_if_ = nullptr;
    const audio_codec_ctrl_if_t* out_ctrl_if_ = nullptr;
    const audio_codec_ctrl_if_t* in_ctrl_if_ = nullptr;
    const audio_codec_gpio_if_t* gpio_if_ = nullptr;
    const audio_codec_if_t* out_codec_if_ = nullptr;
    const audio_codec_if_t* in_codec_if_ = nullptr;
    esp_codec_dev_handle_t output_dev_ = nullptr;
    esp_codec_dev_handle_t input_dev_ = nullptr;

    std::mutex ctrl_mutex_;
    std::mutex tx_mutex_;
};

}  // namespace hm

#endif  // HM_BOARD_BOX_AUDIO_CODEC_H_
