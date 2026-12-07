// SPDX-License-Identifier: AGPL-3.0-only
// CHD-ESP32-S3-BOX ES8311 + ES7210 full-duplex codec driver (zero runtime ESP_ERROR_CHECK).

#include "board/box_audio_codec.h"

#include <array>
#include <cassert>
#include <esp_log.h>

#include "touch_ft6336.h"

namespace hm {

namespace {
constexpr const char* kTag = "HM_BOX_AUDIO";
constexpr uint32_t kDmaDescNum = 6;
constexpr uint32_t kDmaFrameNum = 240;

template <typename Fn>
esp_err_t RetryCodecI2cOnTimeout(const char* op, Fn&& fn) {
    SharedI2c1AccessGuard i2c_guard;
    esp_err_t err = fn();
    if (err == ESP_ERR_TIMEOUT) {
        ESP_LOGW(kTag, "%s timed out on shared I2C1, retrying once", op);
        err = fn();
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "%s failed: %s (0x%x)", op, esp_err_to_name(err),
                 static_cast<unsigned>(err));
    }
    return err;
}
}  // namespace

BoxAudioCodec::BoxAudioCodec(i2c_master_bus_handle_t i2c_bus,
                             int sample_rate,
                             gpio_num_t mclk,
                             gpio_num_t bclk,
                             gpio_num_t ws,
                             gpio_num_t dout,
                             gpio_num_t din,
                             gpio_num_t pa_pin,
                             uint8_t es8311_addr,
                             uint8_t es7210_addr,
                             bool input_reference,
                             int initial_volume,
                             int max_output_volume,
                             float input_gain,
                             int ref_gain_channel,
                             float ref_gain,
                             float pa_voltage)
    : sample_rate_(sample_rate),
      input_reference_(input_reference),
      max_output_volume_(std::clamp(max_output_volume, 0, 100)),
      input_gain_(input_gain),
      ref_gain_channel_(ref_gain_channel),
      ref_gain_(ref_gain) {
    output_volume_.store(std::clamp(initial_volume, 0, max_output_volume_),
                         std::memory_order_relaxed);
    CreateDuplexChannels(mclk, bclk, ws, dout, din);

    audio_codec_i2s_cfg_t i2s_cfg = {};
    i2s_cfg.port = I2S_NUM_0;
    i2s_cfg.rx_handle = rx_handle_;
    i2s_cfg.tx_handle = tx_handle_;
    data_if_ = audio_codec_new_i2s_data(&i2s_cfg);
    assert(data_if_ != nullptr);

    {
        // Pause FT6336/IMU I2C1 polling and serialize bus_add_device() against
        // already-running LVGL timers during codec initialization (P1-1).
        SharedI2c1PollPauseGuard poll_pause;
        SharedI2c1AccessGuard i2c_guard;

        audio_codec_i2c_cfg_t i2c_cfg = {};
        i2c_cfg.port = static_cast<i2c_port_t>(1);
        i2c_cfg.addr = es8311_addr;
        i2c_cfg.bus_handle = i2c_bus;
        out_ctrl_if_ = audio_codec_new_i2c_ctrl(&i2c_cfg);
        assert(out_ctrl_if_ != nullptr);

        gpio_if_ = audio_codec_new_gpio();
        assert(gpio_if_ != nullptr);

        es8311_codec_cfg_t es8311_cfg = {};
        es8311_cfg.ctrl_if = out_ctrl_if_;
        es8311_cfg.gpio_if = gpio_if_;
        es8311_cfg.codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC;
        es8311_cfg.pa_pin = pa_pin;
        es8311_cfg.use_mclk = true;
        es8311_cfg.hw_gain.pa_voltage = pa_voltage;
        es8311_cfg.hw_gain.codec_dac_voltage = 3.3f;
        out_codec_if_ = es8311_codec_new(&es8311_cfg);
        assert(out_codec_if_ != nullptr);

        esp_codec_dev_cfg_t dev_cfg = {};
        dev_cfg.dev_type = ESP_CODEC_DEV_TYPE_OUT;
        dev_cfg.codec_if = out_codec_if_;
        dev_cfg.data_if = data_if_;
        output_dev_ = esp_codec_dev_new(&dev_cfg);
        assert(output_dev_ != nullptr);

        i2c_cfg.addr = es7210_addr;
        in_ctrl_if_ = audio_codec_new_i2c_ctrl(&i2c_cfg);
        assert(in_ctrl_if_ != nullptr);

        es7210_codec_cfg_t es7210_cfg = {};
        es7210_cfg.ctrl_if = in_ctrl_if_;
        es7210_cfg.mic_selected =
            ES7210_SEL_MIC1 | ES7210_SEL_MIC2 | ES7210_SEL_MIC3 | ES7210_SEL_MIC4;
        in_codec_if_ = es7210_codec_new(&es7210_cfg);
        assert(in_codec_if_ != nullptr);

        dev_cfg.dev_type = ESP_CODEC_DEV_TYPE_IN;
        dev_cfg.codec_if = in_codec_if_;
        input_dev_ = esp_codec_dev_new(&dev_cfg);
        assert(input_dev_ != nullptr);
    }

    ESP_LOGI(kTag, "BoxAudioCodec ready (%d Hz fixed full-duplex, ref=%d, vol=%d)",
             sample_rate_, input_reference_ ? 1 : 0, OutputVolume());
}

BoxAudioCodec::~BoxAudioCodec() {
    SharedI2c1PollPauseGuard poll_pause;
    SharedI2c1AccessGuard i2c_guard;
    if (output_dev_ != nullptr) {
        esp_codec_dev_close(output_dev_);
        esp_codec_dev_delete(output_dev_);
    }
    if (input_dev_ != nullptr) {
        esp_codec_dev_close(input_dev_);
        esp_codec_dev_delete(input_dev_);
    }
    if (in_codec_if_) audio_codec_delete_codec_if(in_codec_if_);
    if (in_ctrl_if_) audio_codec_delete_ctrl_if(in_ctrl_if_);
    if (out_codec_if_) audio_codec_delete_codec_if(out_codec_if_);
    if (out_ctrl_if_) audio_codec_delete_ctrl_if(out_ctrl_if_);
    if (gpio_if_) audio_codec_delete_gpio_if(gpio_if_);
    if (data_if_) audio_codec_delete_data_if(data_if_);
}

void BoxAudioCodec::CreateDuplexChannels(gpio_num_t mclk, gpio_num_t bclk, gpio_num_t ws,
                                         gpio_num_t dout, gpio_num_t din) {
    i2s_chan_config_t chan_cfg = {};
    chan_cfg.id = I2S_NUM_0;
    chan_cfg.role = I2S_ROLE_MASTER;
    chan_cfg.dma_desc_num = kDmaDescNum;
    chan_cfg.dma_frame_num = kDmaFrameNum;
    chan_cfg.auto_clear_after_cb = true;
    chan_cfg.auto_clear_before_cb = false;
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &tx_handle_, &rx_handle_));

    i2s_std_config_t std_cfg = {};
    std_cfg.clk_cfg.sample_rate_hz = static_cast<uint32_t>(sample_rate_);
    std_cfg.clk_cfg.clk_src = I2S_CLK_SRC_DEFAULT;
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    std_cfg.slot_cfg.data_bit_width = I2S_DATA_BIT_WIDTH_16BIT;
    std_cfg.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO;
    std_cfg.slot_cfg.slot_mode = I2S_SLOT_MODE_STEREO;
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;
    std_cfg.slot_cfg.ws_width = I2S_DATA_BIT_WIDTH_16BIT;
    std_cfg.slot_cfg.bit_shift = true;
    std_cfg.slot_cfg.left_align = true;
    std_cfg.gpio_cfg.mclk = mclk;
    std_cfg.gpio_cfg.bclk = bclk;
    std_cfg.gpio_cfg.ws = ws;
    std_cfg.gpio_cfg.dout = dout;
    std_cfg.gpio_cfg.din = I2S_GPIO_UNUSED;

    i2s_tdm_config_t tdm_cfg = {};
    tdm_cfg.clk_cfg.sample_rate_hz = static_cast<uint32_t>(sample_rate_);
    tdm_cfg.clk_cfg.clk_src = I2S_CLK_SRC_DEFAULT;
    tdm_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    tdm_cfg.clk_cfg.bclk_div = 8;
    tdm_cfg.slot_cfg.data_bit_width = I2S_DATA_BIT_WIDTH_16BIT;
    tdm_cfg.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO;
    tdm_cfg.slot_cfg.slot_mode = I2S_SLOT_MODE_STEREO;
    tdm_cfg.slot_cfg.slot_mask = static_cast<i2s_tdm_slot_mask_t>(
        I2S_TDM_SLOT0 | I2S_TDM_SLOT1 | I2S_TDM_SLOT2 | I2S_TDM_SLOT3);
    tdm_cfg.slot_cfg.ws_width = I2S_TDM_AUTO_WS_WIDTH;
    tdm_cfg.slot_cfg.bit_shift = true;
    tdm_cfg.slot_cfg.total_slot = I2S_TDM_AUTO_SLOT_NUM;
    tdm_cfg.gpio_cfg.mclk = mclk;
    tdm_cfg.gpio_cfg.bclk = bclk;
    tdm_cfg.gpio_cfg.ws = ws;
    tdm_cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;
    tdm_cfg.gpio_cfg.din = din;

    // Fixed 24 kHz clocks enabled once at boot — never dynamically reconfigured.
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx_handle_, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_init_tdm_mode(rx_handle_, &tdm_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(tx_handle_));
    ESP_ERROR_CHECK(i2s_channel_enable(rx_handle_));
}

void BoxAudioCodec::SetOutputVolume(int volume) {
    const int clamped = std::clamp(volume, 0, max_output_volume_);
    if (volume > max_output_volume_) {
        ESP_LOGI(kTag, "Capping requested volume %d -> %d (hardware PA safety limit)", volume,
                 clamped);
    }
    std::lock_guard<std::mutex> lock(ctrl_mutex_);
    RetryCodecI2cOnTimeout("esp_codec_dev_set_out_vol",
                           [&]() { return esp_codec_dev_set_out_vol(output_dev_, clamped); });
    AudioCodec::SetOutputVolume(clamped);
}

void BoxAudioCodec::EnableInput(bool enable) {
    std::lock_guard<std::mutex> lock(ctrl_mutex_);
    if (enable == input_enabled_.load(std::memory_order_relaxed)) {
        return;
    }
    if (enable) {
        esp_codec_dev_sample_info_t fs = {};
        fs.bits_per_sample = 16;
        fs.channel = 4;
        fs.channel_mask = ESP_CODEC_DEV_MAKE_CHANNEL_MASK(0);
        if (input_reference_) {
            fs.channel_mask |= ESP_CODEC_DEV_MAKE_CHANNEL_MASK(1);
        }
        fs.sample_rate = static_cast<uint32_t>(sample_rate_);

        if (RetryCodecI2cOnTimeout("esp_codec_dev_open(in)",
                                   [&]() { return esp_codec_dev_open(input_dev_, &fs); }) !=
            ESP_OK) {
            return;
        }
        RetryCodecI2cOnTimeout("esp_codec_dev_set_in_channel_gain(mic)", [&]() {
            return esp_codec_dev_set_in_channel_gain(
                input_dev_, ESP_CODEC_DEV_MAKE_CHANNEL_MASK(0), input_gain_);
        });
        if (input_reference_ && ref_gain_channel_ >= 0) {
            // ES7210 gain masks use physical MIC numbering (MIC3 = index 2) while
            // TDM slot order is [MIC1, MIC3, MIC2, MIC4].
            RetryCodecI2cOnTimeout("esp_codec_dev_set_in_channel_gain(ref)", [&]() {
                return esp_codec_dev_set_in_channel_gain(
                    input_dev_, ESP_CODEC_DEV_MAKE_CHANNEL_MASK(ref_gain_channel_), ref_gain_);
            });
        }
    } else {
        RetryCodecI2cOnTimeout("esp_codec_dev_close(in)",
                               [&]() { return esp_codec_dev_close(input_dev_); });
    }
    input_enabled_.store(enable, std::memory_order_release);
}

void BoxAudioCodec::EnableOutput(bool enable) {
    std::lock_guard<std::mutex> lock(ctrl_mutex_);
    if (enable == output_enabled_.load(std::memory_order_relaxed)) {
        return;
    }
    if (enable) {
        esp_codec_dev_sample_info_t fs = {};
        fs.bits_per_sample = 16;
        fs.channel = 1;
        fs.sample_rate = static_cast<uint32_t>(sample_rate_);
        if (RetryCodecI2cOnTimeout("esp_codec_dev_open(out)",
                                   [&]() { return esp_codec_dev_open(output_dev_, &fs); }) !=
            ESP_OK) {
            return;
        }
        const int vol = OutputVolume();
        RetryCodecI2cOnTimeout("esp_codec_dev_set_out_vol",
                               [&]() { return esp_codec_dev_set_out_vol(output_dev_, vol); });
    } else {
        RetryCodecI2cOnTimeout("esp_codec_dev_close(out)",
                               [&]() { return esp_codec_dev_close(output_dev_); });
    }
    output_enabled_.store(enable, std::memory_order_release);
}

int BoxAudioCodec::Read(int16_t* dest, int samples) {
    if (!input_enabled_.load(std::memory_order_acquire) || dest == nullptr || samples <= 0) {
        return 0;
    }
    const esp_err_t err =
        esp_codec_dev_read(input_dev_, dest, static_cast<int>(samples * sizeof(int16_t)));
    if (err != ESP_OK) {
        return 0;
    }
    return samples;
}

int BoxAudioCodec::Write(const int16_t* data, int samples) {
    std::lock_guard<std::mutex> lock(tx_mutex_);
    if (!output_enabled_.load(std::memory_order_acquire) || data == nullptr || samples <= 0) {
        return 0;
    }
    const esp_err_t err = esp_codec_dev_write(output_dev_, const_cast<int16_t*>(data),
                                              static_cast<int>(samples * sizeof(int16_t)));
    if (err != ESP_OK) {
        return 0;
    }
    return samples;
}

void BoxAudioCodec::FlushOutput() {
    if (!output_enabled_.load(std::memory_order_acquire)) {
        return;
    }
    // Push 20 ms of silence (480 samples @ 24 kHz) to overwrite DMA buffers cleanly
    // without touching I2S0 TX enable (which shares clocks with full-duplex RX).
    static constexpr std::array<int16_t, 480> kSilence = {};
    Write(kSilence.data(), static_cast<int>(kSilence.size()));
}

}  // namespace hm
