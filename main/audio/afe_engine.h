// SPDX-License-Identifier: AGPL-3.0-only
// ESP-SR AFE 2.4.7 engine wrapper ("MR" with hardware reference AEC on CHD,
// "M" on simplex/headless boards) + WakeNet9 detection + WebRTC VAD.

#ifndef HM_AUDIO_AFE_ENGINE_H_
#define HM_AUDIO_AFE_ENGINE_H_

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <esp_afe_config.h>
#include <esp_afe_sr_iface.h>
#include <esp_afe_sr_models.h>
#include <model_path.h>
#include <mutex>

namespace hm {

struct AfeFetchFrame {
    const int16_t* cleaned_pcm = nullptr;
    size_t sample_count = 0;
    bool vad_speech = false;
    bool wakeup_detected = false;
    float raw_mic_dbfs = -120.0f;
    float ref_dbfs = -120.0f;
    float cleaned_dbfs = -120.0f;
    // Normalized mean-square power (0..1) aligned to this fetched frame for
    // exact sample-weighted RMS averaging across 80 ms uplink block boundaries.
    float raw_mic_ms = 0.0f;
    float ref_ms = 0.0f;
};

class AfeEngine {
public:
    static constexpr size_t kEnergyRingCap = 48;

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

    // Thread-safe: records desired WakeNet9 state and defers the ESP-SR handle
    // mutation onto the sole-owner Fetch() task (hm_afe) to eliminate races.
    void SetWakeEnabled(bool enabled);

private:
    struct PreAfeEnergy {
        float raw_mic_ms = 0.0f;
        float ref_ms = 0.0f;
    };

    const esp_afe_sr_iface_t* afe_iface_ = nullptr;
    esp_afe_sr_data_t* afe_data_ = nullptr;
    bool has_hw_reference_ = false;
    bool has_wakenet_ = false;
    int feed_chunk_samples_ = 512;
    std::atomic<bool> wake_enabled_{true};
    std::atomic<bool> wake_enabled_dirty_{false};

    // Bounded FIFO ring aligning pre-AFE (mic, ref) energy pushed in Feed()
    // with post-AFE frames popped in Fetch() across ESP-SR's internal latency.
    std::mutex energy_mutex_;
    std::array<PreAfeEnergy, kEnergyRingCap> energy_ring_{};
    size_t energy_head_ = 0;
    size_t energy_count_ = 0;
    PreAfeEnergy last_popped_energy_{};
};

}  // namespace hm

#endif  // HM_AUDIO_AFE_ENGINE_H_
