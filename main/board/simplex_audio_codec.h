// SPDX-License-Identifier: AGPL-3.0-only
// Simplex I2S AudioCodec (I2S0 TX 24 kHz + I2S1 RX 16 kHz, quadratic SW volume).
// Used by Xingzhi Cube 1.54" (CubeBox) and Generic Headless ESP32-S3 boards.

#ifndef HM_BOARD_SIMPLEX_AUDIO_CODEC_H_
#define HM_BOARD_SIMPLEX_AUDIO_CODEC_H_

#include <driver/gpio.h>
#include <driver/i2s_std.h>
#include <mutex>
#include <vector>

#include "board/audio_codec.h"

namespace hm {

class SimplexAudioCodec : public AudioCodec {
public:
    SimplexAudioCodec(int input_sample_rate,
                      int output_sample_rate,
                      gpio_num_t spk_bclk,
                      gpio_num_t spk_ws,
                      gpio_num_t spk_dout,
                      gpio_num_t mic_sck,
                      gpio_num_t mic_ws,
                      gpio_num_t mic_din,
                      int initial_volume = 70);
    ~SimplexAudioCodec() override;

    bool IsDuplex() const override { return false; }
    bool HasHardwareReference() const override { return false; }
    int InputSampleRate() const override { return input_sample_rate_; }
    int OutputSampleRate() const override { return output_sample_rate_; }
    int InputChannels() const override { return 1; }

    void EnableInput(bool enable) override;
    void EnableOutput(bool enable) override;

    int Read(int16_t* dest, int samples) override;
    int Write(const int16_t* data, int samples) override;
    void FlushOutput() override;

private:
    int input_sample_rate_ = 16000;
    int output_sample_rate_ = 24000;
    i2s_chan_handle_t tx_handle_ = nullptr;
    i2s_chan_handle_t rx_handle_ = nullptr;
    std::mutex tx_mutex_;
    std::mutex rx_mutex_;
    std::vector<int32_t> rx_raw_buf_;
    std::vector<int32_t> tx_out_buf_;
};

}  // namespace hm

#endif  // HM_BOARD_SIMPLEX_AUDIO_CODEC_H_
