// SPDX-License-Identifier: AGPL-3.0-only
// ESP-SR AFE 2.4.7 engine wrapper ("MR" with hardware reference AEC on CHD,
// "M" on simplex/headless boards) + WakeNet9 detection + WebRTC VAD.

#ifndef HM_AUDIO_AFE_ENGINE_H_
#define HM_AUDIO_AFE_ENGINE_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <esp_afe_config.h>
#include <esp_afe_sr_iface.h>
#include <esp_afe_sr_models.h>
#include <model_path.h>

namespace hm {

struct AfeFetchFrame {
    const int16_t* cleaned_pcm = nullptr;
    size_t sample_count = 0;
    bool vad_speech = false;
    bool wakeup_detected = false;
    float raw_mic_dbfs = -120.0f;
    float ref_dbfs = -120.0f;
    float cleaned_dbfs = -120.0f;
};

class AfeEngine {
public:
    AfeEngine() = default;
    ~AfeEngine();

    bool Init(bool has_hw_reference, srmodel_list_t* models);
    void Deinit();

    bool IsReady() const { return afe_data_ != nullptr; }
    bool HasWakeNet() const { return has_wakenet_; }
    bool HasHwReference() const { return has_hw_reference_; }
    int FeedChunkSamples() const { return feed_chunk_samples_; }  // per channel
    int InputChannels() const { return has_hw_reference_ ? 2 : 1; }

    // Feed interleaved 16 kHz PCM ([M, R] if has_hw_reference, else [M]).
    void Feed(const int16_t* interleaved_16k);

    // Fetch next processed frame (typically 512 samples = 32 ms @ 16 kHz).
    bool Fetch(AfeFetchFrame* out, uint32_t timeout_ms = 200);

    // Enable or disable WakeNet9 (disabled while muted or during full-duplex S2S).
    void SetWakeEnabled(bool enabled);

private:
    const esp_afe_sr_iface_t* afe_iface_ = nullptr;
    esp_afe_sr_data_t* afe_data_ = nullptr;
    bool has_hw_reference_ = false;
    bool has_wakenet_ = false;
    int feed_chunk_samples_ = 512;
    std::atomic<bool> wake_enabled_{true};
    std::atomic<float> last_raw_mic_dbfs_{-120.0f};
    std::atomic<float> last_ref_dbfs_{-120.0f};
};

}  // namespace hm

#endif  // HM_AUDIO_AFE_ENGINE_H_
