// SPDX-License-Identifier: AGPL-3.0-only
// Simplex I2S AudioCodec implementation (I2S0 TX + I2S1 RX, quadratic SW volume).

#include "board/simplex_audio_codec.h"

#include <array>
#include <cmath>
#include <esp_log.h>
#include <vector>

namespace hm {

namespace {
constexpr const char* kTag = "HM_SIMPLEX_AUDIO";
constexpr uint32_t kDmaDescNum = 6;
constexpr uint32_t kDmaFrameNum = 240;
}  // namespace

SimplexAudioCodec::SimplexAudioCodec(int input_sample_rate,
                                     int output_sample_rate,
                                     gpio_num_t spk_bclk,
                                     gpio_num_t spk_ws,
                                     gpio_num_t spk_dout,
                                     gpio_num_t mic_sck,
                                     gpio_num_t mic_ws,
                                     gpio_num_t mic_din,
                                     int initial_volume)
    : input_sample_rate_(input_sample_rate), output_sample_rate_(output_sample_rate) {
    output_volume_.store(std::clamp(initial_volume, 0, 100), std::memory_order_relaxed);

    i2s_chan_config_t chan_cfg = {};
    chan_cfg.id = I2S_NUM_0;
    chan_cfg.role = I2S_ROLE_MASTER;
    chan_cfg.dma_desc_num = kDmaDescNum;
    chan_cfg.dma_frame_num = kDmaFrameNum;
    chan_cfg.auto_clear_after_cb = true;
    chan_cfg.auto_clear_before_cb = false;
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &tx_handle_, nullptr));

    i2s_std_config_t std_cfg = {};
    std_cfg.clk_cfg.sample_rate_hz = static_cast<uint32_t>(output_sample_rate_);
    std_cfg.clk_cfg.clk_src = I2S_CLK_SRC_DEFAULT;
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    std_cfg.slot_cfg.data_bit_width = I2S_DATA_BIT_WIDTH_32BIT;
    std_cfg.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO;
    std_cfg.slot_cfg.slot_mode = I2S_SLOT_MODE_MONO;
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
    std_cfg.slot_cfg.ws_width = I2S_DATA_BIT_WIDTH_32BIT;
    std_cfg.slot_cfg.bit_shift = true;
    std_cfg.slot_cfg.left_align = true;
    std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.bclk = spk_bclk;
    std_cfg.gpio_cfg.ws = spk_ws;
    std_cfg.gpio_cfg.dout = spk_dout;
    std_cfg.gpio_cfg.din = I2S_GPIO_UNUSED;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx_handle_, &std_cfg));

    chan_cfg.id = I2S_NUM_1;
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, nullptr, &rx_handle_));
    std_cfg.clk_cfg.sample_rate_hz = static_cast<uint32_t>(input_sample_rate_);
    std_cfg.gpio_cfg.bclk = mic_sck;
    std_cfg.gpio_cfg.ws = mic_ws;
    std_cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.din = mic_din;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(rx_handle_, &std_cfg));

    ESP_LOGI(kTag, "Simplex I2S ready (RX=%d Hz I2S1, TX=%d Hz I2S0)",
             input_sample_rate_, output_sample_rate_);
}

SimplexAudioCodec::~SimplexAudioCodec() {
    EnableInput(false);
    EnableOutput(false);
    if (rx_handle_ != nullptr) i2s_del_channel(rx_handle_);
    if (tx_handle_ != nullptr) i2s_del_channel(tx_handle_);
}

void SimplexAudioCodec::EnableInput(bool enable) {
    std::lock_guard<std::mutex> lock(rx_mutex_);
    if (enable == input_enabled_.load(std::memory_order_relaxed)) {
        return;
    }
    const esp_err_t err = enable ? i2s_channel_enable(rx_handle_) : i2s_channel_disable(rx_handle_);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "EnableInput(%d) failed: %s", enable ? 1 : 0, esp_err_to_name(err));
        return;
    }
    input_enabled_.store(enable, std::memory_order_release);
}

void SimplexAudioCodec::EnableOutput(bool enable) {
    std::lock_guard<std::mutex> lock(tx_mutex_);
    if (enable == output_enabled_.load(std::memory_order_relaxed)) {
        return;
    }
    const esp_err_t err = enable ? i2s_channel_enable(tx_handle_) : i2s_channel_disable(tx_handle_);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "EnableOutput(%d) failed: %s", enable ? 1 : 0, esp_err_to_name(err));
        return;
    }
    output_enabled_.store(enable, std::memory_order_release);
}

int SimplexAudioCodec::Read(int16_t* dest, int samples) {
    std::lock_guard<std::mutex> lock(rx_mutex_);
    if (!input_enabled_.load(std::memory_order_acquire) || dest == nullptr || samples <= 0) {
        return 0;
    }
    rx_raw_buf_.resize(static_cast<size_t>(samples));
    size_t bytes_read = 0;
    const esp_err_t err = i2s_channel_read(rx_handle_, rx_raw_buf_.data(),
                                           rx_raw_buf_.size() * sizeof(int32_t), &bytes_read, 200);
    if (err != ESP_OK || bytes_read == 0) {
        return 0;
    }
    const int n = static_cast<int>(bytes_read / sizeof(int32_t));
    for (int i = 0; i < n; ++i) {
        const int32_t v = rx_raw_buf_[i] >> 12;
        dest[i] = static_cast<int16_t>(std::clamp<int32_t>(v, -INT16_MAX, INT16_MAX));
    }
    return n;
}

int SimplexAudioCodec::Write(const int16_t* data, int samples) {
    std::lock_guard<std::mutex> lock(tx_mutex_);
    if (!output_enabled_.load(std::memory_order_acquire) || data == nullptr || samples <= 0) {
        return 0;
    }
    tx_out_buf_.resize(static_cast<size_t>(samples));
    const double norm = static_cast<double>(OutputVolume()) / 100.0;
    const int32_t factor = static_cast<int32_t>(norm * norm * 65536.0);
    for (int i = 0; i < samples; ++i) {
        const int64_t scaled = static_cast<int64_t>(data[i]) * factor;
        tx_out_buf_[i] = static_cast<int32_t>(
            std::clamp<int64_t>(scaled, INT32_MIN, INT32_MAX));
    }
    size_t bytes_written = 0;
    const esp_err_t err = i2s_channel_write(tx_handle_, tx_out_buf_.data(),
                                            tx_out_buf_.size() * sizeof(int32_t),
                                            &bytes_written, 200);
    if (err != ESP_OK) {
        return 0;
    }
    return static_cast<int>(bytes_written / sizeof(int32_t));
}

void SimplexAudioCodec::FlushOutput() {
    if (!output_enabled_.load(std::memory_order_acquire)) {
        return;
    }
    static constexpr std::array<int16_t, 480> kSilence = {};
    Write(kSilence.data(), static_cast<int>(kSilence.size()));
}

}  // namespace hm
