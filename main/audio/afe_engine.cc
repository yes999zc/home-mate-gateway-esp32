// SPDX-License-Identifier: AGPL-3.0-only
// ESP-SR AFE 2.4.7 engine implementation.

#include "audio/afe_engine.h"

#include <cmath>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>

#include "audio/duplex_echo_gate.h"

namespace hm {

namespace {
constexpr const char* kTag = "HM_AFE";
}  // namespace

AfeEngine::~AfeEngine() {
    Deinit();
}

void AfeEngine::Deinit() {
    if (afe_iface_ != nullptr && afe_data_ != nullptr) {
        afe_iface_->destroy(afe_data_);
    }
    afe_data_ = nullptr;
    afe_iface_ = nullptr;
    has_wakenet_ = false;
}

bool AfeEngine::Init(bool has_hw_reference, srmodel_list_t* models) {
    Deinit();
    has_hw_reference_ = has_hw_reference;

    const char* input_fmt = has_hw_reference ? "MR" : "M";
    const afe_type_t afe_type = has_hw_reference ? AFE_TYPE_SR : AFE_TYPE_SR;
    afe_config_t* cfg = afe_config_init(input_fmt, models, afe_type, AFE_MODE_HIGH_PERF);
    if (cfg == nullptr) {
        ESP_LOGE(kTag, "afe_config_init(%s) failed", input_fmt);
        return false;
    }

    cfg->aec_init = has_hw_reference;
    if (has_hw_reference) {
        cfg->aec_mode = AEC_MODE_SR_HIGH_PERF;
        cfg->aec_filter_length = 4;
    }
    cfg->se_init = false;
    cfg->ns_init = true;
    cfg->vad_init = true;
    cfg->vad_mode = VAD_MODE_2;
    cfg->vad_min_speech_ms = 128;
    cfg->vad_min_noise_ms = 500;
    cfg->agc_init = false;
    cfg->afe_perferred_core = 1;
    cfg->afe_perferred_priority = 5;
    cfg->afe_ringbuf_size = 40;
    cfg->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;

    // Enable WakeNet9 if a wake model was loaded from the `assets` partition.
    if (models != nullptr) {
        char* wn_name = esp_srmodel_filter(models, ESP_WN_PREFIX, nullptr);
        if (wn_name != nullptr) {
            cfg->wakenet_init = true;
            cfg->wakenet_model_name = wn_name;
            cfg->wakenet_mode = DET_MODE_90;
            has_wakenet_ = true;
            ESP_LOGI(kTag, "WakeNet9 model selected: %s", wn_name);
        } else {
            cfg->wakenet_init = false;
            has_wakenet_ = false;
            ESP_LOGW(kTag, "No WakeNet9 model found in srmodels; button wake remains active");
        }
    } else {
        cfg->wakenet_init = false;
        has_wakenet_ = false;
    }

    afe_iface_ = esp_afe_handle_from_config(cfg);
    if (afe_iface_ == nullptr) {
        ESP_LOGE(kTag, "esp_afe_handle_from_config failed");
        afe_config_free(cfg);
        return false;
    }
    afe_data_ = afe_iface_->create_from_config(cfg);
    afe_config_free(cfg);

    if (afe_data_ == nullptr) {
        ESP_LOGE(kTag, "AFE create_from_config failed");
        afe_iface_ = nullptr;
        has_wakenet_ = false;
        return false;
    }

    feed_chunk_samples_ = afe_iface_->get_feed_chunksize(afe_data_);
    ESP_LOGI(kTag, "ESP-SR AFE ready (fmt=%s aec=%d wakenet=%d feed_chunk=%d)",
             input_fmt, has_hw_reference ? 1 : 0, has_wakenet_ ? 1 : 0, feed_chunk_samples_);
    return true;
}

void AfeEngine::SetWakeEnabled(bool enabled) {
    wake_enabled_.store(enabled, std::memory_order_release);
    if (afe_iface_ != nullptr && afe_data_ != nullptr && has_wakenet_) {
        if (enabled) {
            afe_iface_->enable_wakenet(afe_data_);
        } else {
            afe_iface_->disable_wakenet(afe_data_);
        }
    }
}

void AfeEngine::Feed(const int16_t* interleaved_16k) {
    if (afe_iface_ == nullptr || afe_data_ == nullptr || interleaved_16k == nullptr) {
        return;
    }

    // Track pre-AFE MIC1 and HW REF (MIC3) RMS for DuplexEchoGate ERLE telemetry.
    const int n = feed_chunk_samples_;
    if (has_hw_reference_) {
        double mic_sq = 0.0;
        double ref_sq = 0.0;
        for (int i = 0; i < n; ++i) {
            const double m = static_cast<double>(interleaved_16k[i * 2]);
            const double r = static_cast<double>(interleaved_16k[i * 2 + 1]);
            mic_sq += m * m;
            ref_sq += r * r;
        }
        const double mic_rms = std::sqrt(mic_sq / n) / 32768.0;
        const double ref_rms = std::sqrt(ref_sq / n) / 32768.0;
        const float mic_db = mic_rms <= 1e-6 ? -120.0f : static_cast<float>(20.0 * std::log10(mic_rms));
        const float ref_db = ref_rms <= 1e-6 ? -120.0f : static_cast<float>(20.0 * std::log10(ref_rms));
        last_raw_mic_dbfs_.store(mic_db, std::memory_order_relaxed);
        last_ref_dbfs_.store(ref_db, std::memory_order_relaxed);
    } else {
        last_raw_mic_dbfs_.store(
            DuplexEchoGate::ComputeRmsDbfs(interleaved_16k, static_cast<size_t>(n)),
            std::memory_order_relaxed);
        last_ref_dbfs_.store(-120.0f, std::memory_order_relaxed);
    }

    afe_iface_->feed(afe_data_, interleaved_16k);
}

bool AfeEngine::Fetch(AfeFetchFrame* out, uint32_t timeout_ms) {
    if (afe_iface_ == nullptr || afe_data_ == nullptr || out == nullptr) {
        return false;
    }
    *out = AfeFetchFrame{};
    afe_fetch_result_t* res =
        afe_iface_->fetch_with_delay(afe_data_, pdMS_TO_TICKS(timeout_ms));
    if (res == nullptr || res->ret_value == ESP_FAIL || res->data == nullptr ||
        res->data_size <= 0) {
        return false;
    }
    out->cleaned_pcm = res->data;
    out->sample_count = static_cast<size_t>(res->data_size) / sizeof(int16_t);
    out->vad_speech = (res->vad_state == VAD_SPEECH);
    out->wakeup_detected =
        wake_enabled_.load(std::memory_order_acquire) && (res->wakeup_state == WAKENET_DETECTED);
    out->raw_mic_dbfs = last_raw_mic_dbfs_.load(std::memory_order_relaxed);
    out->ref_dbfs = last_ref_dbfs_.load(std::memory_order_relaxed);
    out->cleaned_dbfs = DuplexEchoGate::ComputeRmsDbfs(out->cleaned_pcm, out->sample_count);
    return true;
}

}  // namespace hm
