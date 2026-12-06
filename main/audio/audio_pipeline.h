// SPDX-License-Identifier: AGPL-3.0-only
// AudioPipeline: 80 ms AudioChunk uplink framer, playback queue + resampler,
// WakeNet9 / Half-Duplex / Full-Duplex S2S DuplexEchoGate orchestration.

#ifndef HM_AUDIO_AUDIO_PIPELINE_H_
#define HM_AUDIO_AUDIO_PIPELINE_H_

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "audio/afe_engine.h"
#include "audio/duplex_echo_gate.h"
#include "audio/resampler.h"
#include "board/audio_codec.h"
#include "protocol/northbound_frames.h"

namespace hm {

class AudioPipeline {
public:
    static constexpr size_t kUplinkBlockSamples = 1280;  // 80 ms @ 16 kHz mono

    struct Callbacks {
        std::function<void(const int16_t* pcm, size_t samples, bool vad_speech,
                           std::optional<bool> echo_gated)>
            on_audio_chunk;
        std::function<void(float rms_dbfs, uint64_t lag_ms, float snr_db)> on_wake_detected;
        std::function<void(const std::string& task_id, const std::string& stage)> on_play_receipt;
        std::function<void(const std::string& task_id, uint64_t played_ms)> on_play_finished;
        std::function<void(const std::string& task_id, uint64_t played_ms)> on_stop_receipt;
        std::function<void(EchoHealthState health, uint64_t degraded_ms)> on_echo_health_changed;
        std::function<void(const std::array<uint8_t, 8>& bands, uint8_t overall_energy,
                           bool from_playback)>
            on_audio_levels;
    };

    AudioPipeline(AudioCodec* codec, srmodel_list_t* models, bool confirm_double_talk,
                  Callbacks callbacks);
    ~AudioPipeline();

    bool Start();
    void Stop();

    // Runtime state controls
    void SetMuted(bool muted);
    bool IsMuted() const { return muted_.load(std::memory_order_acquire); }

    void SetFullDuplex(bool full_duplex);
    bool IsFullDuplex() const { return full_duplex_.load(std::memory_order_acquire); }

    void SetMicStreaming(bool active);
    bool IsMicStreaming() const { return mic_streaming_.load(std::memory_order_acquire); }

    // Playback commands from hm-core
    void BeginStreamPlay(const std::string& task_id, uint32_t sample_rate, uint16_t channels);
    void PushStreamChunk(const std::string& task_id, uint64_t seq, const std::string& audio_b64);
    void EndStreamPlay(const std::string& task_id);
    // Returns false and populates `error_detail` (without clobbering active playback)
    // if base64 decoding or RIFF/WAVE PCM16 validation fails.
    bool PlayWholeAudio(const std::string& task_id, const std::string& format, uint32_t sample_rate,
                        uint16_t channels, const std::string& audio_b64,
                        std::string* error_detail = nullptr);
    void StopPlay(const std::string& task_id, bool flush);

    // Full teardown on TCP disconnect/EOF (clears all queued playback without hanging).
    void ResetOnDisconnect();

    // Telemetry accessors for UI & keepalive
    bool IsPlaying() const { return playing_live_.load(std::memory_order_acquire); }
    bool HasWakeNet() const { return afe_.HasWakeNet(); }
    EchoHealthState CurrentEchoHealth() const { return last_echo_health_.load(std::memory_order_acquire); }
    uint64_t EchoDegradedMs() const { return echo_degraded_ms_.load(std::memory_order_acquire); }
    uint32_t UplinkChunkCount() const { return uplink_chunks_.load(std::memory_order_relaxed); }
    uint32_t PlaybackChunkCount() const { return playback_chunks_.load(std::memory_order_relaxed); }

private:
    struct PlayPcmBlock {
        std::string task_id;
        uint64_t generation = 0;
        std::vector<int16_t> pcm_24k;
        bool is_end = false;
    };

    static void CaptureTaskEntry(void* arg);
    static void FetchTaskEntry(void* arg);
    static void PlaybackTaskEntry(void* arg);

    void RunCaptureLoop();
    void RunFetchLoop();
    void RunPlaybackLoop();
    void UpdateWakeNetGate();
    void EnqueueDecodedPcm(const std::string& task_id, const uint8_t* raw_bytes, size_t byte_len);
    void MaybeEmitSpectrum(const int16_t* pcm, size_t samples, uint32_t sample_rate_hz,
                           bool from_playback);
    void EmitZeroSpectrum(bool from_playback);

    AudioCodec* codec_ = nullptr;
    AfeEngine afe_;
    DuplexEchoGate echo_gate_;
    Callbacks callbacks_;

    std::atomic<bool> running_{false};
    std::atomic<bool> muted_{false};
    std::atomic<bool> full_duplex_{false};
    std::atomic<bool> mic_streaming_{false};
    std::atomic<bool> playing_live_{false};
    std::atomic<bool> echo_gate_reset_pending_{false};
    std::atomic<EchoHealthState> last_echo_health_{EchoHealthState::kIdle};
    std::atomic<uint64_t> echo_degraded_ms_{0};
    std::atomic<uint32_t> uplink_chunks_{0};
    std::atomic<uint32_t> playback_chunks_{0};
    std::atomic<uint64_t> play_generation_{0};
    std::atomic<int64_t> last_spectrum_emit_us_{0};

    // Playback stream state protected by play_mutex_
    std::mutex play_mutex_;
    std::string active_task_id_;
    uint64_t expected_chunk_seq_ = 0;
    uint64_t active_played_samples_ = 0;
    size_t queued_play_samples_ = 0;
    PlaybackResampler resampler_{24000};
    std::deque<PlayPcmBlock> play_queue_;
    SemaphoreHandle_t play_sem_ = nullptr;

    TaskHandle_t capture_task_ = nullptr;
    TaskHandle_t fetch_task_ = nullptr;
    TaskHandle_t playback_task_ = nullptr;
};

}  // namespace hm

#endif  // HM_AUDIO_AUDIO_PIPELINE_H_
