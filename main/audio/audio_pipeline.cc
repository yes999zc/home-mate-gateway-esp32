// SPDX-License-Identifier: AGPL-3.0-only
// AudioPipeline implementation: fixed-rate I2S capture/playback, ESP-SR AFE,
// 80 ms AudioChunk framing, resampler, and S2S DuplexEchoGate.

#include "audio/audio_pipeline.h"
#include "audio/pcm_spectrum.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <esp_log.h>
#include <esp_timer.h>

namespace hm {

namespace {
constexpr const char* kTag = "HM_AUDIO";
// Bound playback queue by total queued sample duration (5 s @ 24 kHz = 120,000 samples,
// ~240 KiB in PSRAM) rather than a fixed chunk count so short 20 ms chunks and large
// 250 ms chunks receive consistent jitter buffering and bounded memory.
constexpr size_t kMaxPlayQueueSamples = 24000 * 5;

float MeanSquareToDbfs(double ms) {
    if (ms <= 1e-12) {
        return -120.0f;
    }
    return std::max(-120.0f, static_cast<float>(10.0 * std::log10(ms)));
}
}  // namespace

AudioPipeline::AudioPipeline(AudioCodec* codec, srmodel_list_t* models, bool confirm_double_talk,
                             Callbacks callbacks)
    : codec_(codec), callbacks_(std::move(callbacks)) {
    DuplexEchoGate::Config gate_cfg;
    gate_cfg.has_hw_reference = (codec_ != nullptr) && codec_->HasHardwareReference();
    gate_cfg.confirm_double_talk = confirm_double_talk;
    echo_gate_ = DuplexEchoGate(gate_cfg);

    if (codec_ != nullptr) {
        afe_.Init(codec_->HasHardwareReference(), models);
    }
    play_sem_ = xSemaphoreCreateBinary();
}

AudioPipeline::~AudioPipeline() {
    Stop();
    if (play_sem_ != nullptr) {
        vSemaphoreDelete(play_sem_);
        play_sem_ = nullptr;
    }
}

bool AudioPipeline::Start() {
    if (running_.exchange(true) || codec_ == nullptr) {
        return false;
    }
    codec_->EnableInput(true);
    codec_->EnableOutput(true);
    UpdateWakeNetGate();

    // Pin I2S capture to Core 1 alongside ESP-SR AFE so Wi-Fi bursts on Core 0
    // (priority 23) do not starve DMA reads or trigger AFE ringbuffer underruns.
    xTaskCreatePinnedToCore(CaptureTaskEntry, "hm_cap", 6144, this, 6, &capture_task_, 1);
    if (afe_.IsReady()) {
        xTaskCreatePinnedToCore(FetchTaskEntry, "hm_afe", 6144, this, 5, &fetch_task_, 1);
    }
    xTaskCreatePinnedToCore(PlaybackTaskEntry, "hm_play", 6144, this, 5, &playback_task_, 0);
    ESP_LOGI(kTag, "AudioPipeline started (duplex=%d ref=%d wakenet=%d)",
             codec_->IsDuplex() ? 1 : 0, codec_->HasHardwareReference() ? 1 : 0,
             afe_.HasWakeNet() ? 1 : 0);
    return true;
}

void AudioPipeline::Stop() {
    if (!running_.exchange(false)) {
        return;
    }
    if (play_sem_ != nullptr) {
        xSemaphoreGive(play_sem_);
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    if (codec_ != nullptr) {
        codec_->EnableInput(false);
        codec_->EnableOutput(false);
    }
}

void AudioPipeline::UpdateWakeNetGate() {
    // Decision A3: suppress WakeNet9 while muted OR during full-duplex S2S mode.
    const bool enable_wake =
        !muted_.load(std::memory_order_acquire) && !full_duplex_.load(std::memory_order_acquire);
    afe_.SetWakeEnabled(enable_wake);
}

void AudioPipeline::SetMuted(bool muted) {
    muted_.store(muted, std::memory_order_release);
    UpdateWakeNetGate();
    if (muted) {
        EmitZeroSpectrum(false);
    }
}

void AudioPipeline::MaybeEmitSpectrum(const int16_t* pcm, size_t samples, uint32_t sample_rate_hz,
                                      bool from_playback) {
    if (!callbacks_.on_audio_levels || pcm == nullptr || samples == 0) {
        return;
    }
    const int64_t now_us = esp_timer_get_time();
    int64_t prev_us = last_spectrum_emit_us_.load(std::memory_order_relaxed);
    if (now_us - prev_us < 60000LL) {
        return;
    }
    if (!last_spectrum_emit_us_.compare_exchange_strong(prev_us, now_us,
                                                        std::memory_order_acq_rel)) {
        return;
    }
    const AudioSpectrumFrame spec = ComputePcmSpectrum8(pcm, samples, sample_rate_hz);
    callbacks_.on_audio_levels(spec.bands, spec.overall_energy, from_playback);
}

void AudioPipeline::EmitZeroSpectrum(bool from_playback) {
    last_spectrum_emit_us_.store(0, std::memory_order_release);
    if (callbacks_.on_audio_levels) {
        const std::array<uint8_t, 8> zeros{};
        callbacks_.on_audio_levels(zeros, 0, from_playback);
    }
}

void AudioPipeline::SetFullDuplex(bool full_duplex) {
    const bool prev = full_duplex_.exchange(full_duplex, std::memory_order_acq_rel);
    if (prev != full_duplex) {
        // Defer DuplexEchoGate::Reset() onto the FetchTask thread (single owner, zero race).
        echo_gate_reset_pending_.store(true, std::memory_order_release);
        UpdateWakeNetGate();
        ESP_LOGI(kTag, "AudioPipeline duplex mode -> %s", full_duplex ? "full" : "half");
    }
}

void AudioPipeline::SetMicStreaming(bool active) {
    mic_streaming_.store(active, std::memory_order_release);
}

void AudioPipeline::BeginStreamPlay(const std::string& task_id, uint32_t sample_rate,
                                    uint16_t channels) {
    {
        std::lock_guard<std::mutex> lock(play_mutex_);
        play_generation_.fetch_add(1, std::memory_order_acq_rel);
        play_queue_.clear();
        queued_play_samples_ = 0;
        active_task_id_ = task_id;
        expected_chunk_seq_ = 0;
        active_played_samples_ = 0;
        resampler_.Reset(sample_rate, channels);
    }
    playing_live_.store(true, std::memory_order_release);
    if (callbacks_.on_play_receipt) {
        callbacks_.on_play_receipt(task_id, "device_confirmed");
    }
}

void AudioPipeline::EnqueueDecodedPcm(const std::string& task_id, const uint8_t* raw_bytes,
                                      size_t byte_len) {
    if (raw_bytes == nullptr || byte_len < 2) {
        return;
    }
    const size_t pcm_bytes = byte_len & ~static_cast<size_t>(1);
    if (pcm_bytes == 0) {
        return;
    }
    const int16_t* samples = reinterpret_cast<const int16_t*>(raw_bytes);
    const size_t sample_count = pcm_bytes / sizeof(int16_t);

    PlayPcmBlock block;
    block.task_id = task_id;
    {
        std::lock_guard<std::mutex> lock(play_mutex_);
        if (active_task_id_ != task_id) {
            return;
        }
        block.generation = play_generation_.load(std::memory_order_acquire);
        resampler_.Process(samples, sample_count, &block.pcm_24k);
        const size_t add_samples = block.pcm_24k.size();
        while (!play_queue_.empty() && !play_queue_.front().is_end &&
               queued_play_samples_ + add_samples > kMaxPlayQueueSamples) {
            const size_t front_n = play_queue_.front().pcm_24k.size();
            queued_play_samples_ = (front_n <= queued_play_samples_)
                                       ? (queued_play_samples_ - front_n)
                                       : 0;
            play_queue_.pop_front();
        }
        queued_play_samples_ += add_samples;
        play_queue_.push_back(std::move(block));
    }
    playback_chunks_.fetch_add(1, std::memory_order_relaxed);
    if (play_sem_ != nullptr) {
        xSemaphoreGive(play_sem_);
    }
}

void AudioPipeline::PushStreamChunk(const std::string& task_id, uint64_t seq,
                                    const std::string& audio_b64) {
    {
        std::lock_guard<std::mutex> lock(play_mutex_);
        if (active_task_id_ != task_id) {
            return;
        }
        if (seq != expected_chunk_seq_) {
            ESP_LOGW(kTag, "PlayChunk seq gap for %s: expected %llu got %llu",
                     task_id.c_str(), static_cast<unsigned long long>(expected_chunk_seq_),
                     static_cast<unsigned long long>(seq));
        }
        expected_chunk_seq_ = seq + 1;
    }
    std::vector<uint8_t> decoded;
    if (!Base64Decode(audio_b64, &decoded)) {
        ESP_LOGW(kTag, "Failed to base64-decode PlayChunk for %s", task_id.c_str());
        return;
    }
    EnqueueDecodedPcm(task_id, decoded.data(), decoded.size());
}

void AudioPipeline::EndStreamPlay(const std::string& task_id) {
    PlayPcmBlock end_block;
    end_block.task_id = task_id;
    end_block.is_end = true;
    {
        std::lock_guard<std::mutex> lock(play_mutex_);
        if (active_task_id_ != task_id) {
            return;
        }
        end_block.generation = play_generation_.load(std::memory_order_acquire);
        play_queue_.push_back(std::move(end_block));
    }
    if (play_sem_ != nullptr) {
        xSemaphoreGive(play_sem_);
    }
}

bool AudioPipeline::PlayWholeAudio(const std::string& task_id, const std::string& format,
                                   uint32_t sample_rate, uint16_t channels,
                                   const std::string& audio_b64, std::string* error_detail) {
    // Validate base64 and RIFF/WAVE PCM16 BEFORE clobbering active playback or sending device_confirmed.
    std::vector<uint8_t> decoded;
    if (!Base64Decode(audio_b64, &decoded) || decoded.empty()) {
        if (error_detail != nullptr) {
            *error_detail = "invalid_audio_b64";
        }
        ESP_LOGW(kTag, "Rejecting Play %s: invalid or empty audio_b64", task_id.c_str());
        return false;
    }

    bool require_wav = false;
    if (format.size() == 3) {
        std::string lower = format;
        for (char& c : lower) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        require_wav = (lower == "wav");
    }

    ParsedWavPcm16 parsed;
    if (!ParseWavPcm16(decoded.data(), decoded.size(), require_wav, &parsed)) {
        if (error_detail != nullptr) {
            *error_detail = parsed.error.empty() ? "invalid_wav" : parsed.error;
        }
        ESP_LOGW(kTag, "Rejecting Play %s: %s", task_id.c_str(), parsed.error.c_str());
        return false;
    }

    const uint32_t eff_rate = parsed.is_wav ? parsed.sample_rate : sample_rate;
    const uint16_t eff_ch = parsed.is_wav ? parsed.channels : channels;
    BeginStreamPlay(task_id, eff_rate, eff_ch);
    if (parsed.data_bytes > 0) {
        EnqueueDecodedPcm(task_id, decoded.data() + parsed.data_offset, parsed.data_bytes);
    }
    EndStreamPlay(task_id);
    return true;
}

void AudioPipeline::StopPlay(const std::string& task_id, bool flush) {
    uint64_t played_ms = 0;
    bool matched = false;
    {
        std::lock_guard<std::mutex> lock(play_mutex_);
        if (task_id.empty() || active_task_id_ == task_id) {
            matched = true;
            play_generation_.fetch_add(1, std::memory_order_acq_rel);
            played_ms = (active_played_samples_ * 1000ULL) / 24000ULL;
            play_queue_.clear();
            queued_play_samples_ = 0;
            active_task_id_.clear();
            active_played_samples_ = 0;
        }
    }
    if (matched) {
        playing_live_.store(false, std::memory_order_release);
        EmitZeroSpectrum(true);
        if (flush && codec_ != nullptr) {
            codec_->FlushOutput();
        }
    }
    if (!task_id.empty() && callbacks_.on_stop_receipt) {
        callbacks_.on_stop_receipt(task_id, played_ms);
    }
}

void AudioPipeline::ResetOnDisconnect() {
    {
        std::lock_guard<std::mutex> lock(play_mutex_);
        play_generation_.fetch_add(1, std::memory_order_acq_rel);
        play_queue_.clear();
        queued_play_samples_ = 0;
        active_task_id_.clear();
        active_played_samples_ = 0;
    }
    playing_live_.store(false, std::memory_order_release);
    mic_streaming_.store(false, std::memory_order_release);
    EmitZeroSpectrum(true);
    SetFullDuplex(false);
    if (codec_ != nullptr) {
        codec_->FlushOutput();
    }
}

void AudioPipeline::CaptureTaskEntry(void* arg) {
    static_cast<AudioPipeline*>(arg)->RunCaptureLoop();
    vTaskDelete(nullptr);
}

void AudioPipeline::FetchTaskEntry(void* arg) {
    static_cast<AudioPipeline*>(arg)->RunFetchLoop();
    vTaskDelete(nullptr);
}

void AudioPipeline::PlaybackTaskEntry(void* arg) {
    static_cast<AudioPipeline*>(arg)->RunPlaybackLoop();
    vTaskDelete(nullptr);
}

void AudioPipeline::RunCaptureLoop() {
    const int in_rate = codec_->InputSampleRate();
    const int in_ch = codec_->InputChannels();
    const int feed_frames_16k = afe_.IsReady() ? afe_.FeedChunkSamples() : 512;

    // For CHD fixed 24 kHz stereo [MIC, REF], read 3/2 as many frames and downsample 3:2 -> 16 kHz.
    const int read_frames = (in_rate == 24000) ? ((feed_frames_16k * 3) / 2) : feed_frames_16k;
    std::vector<int16_t> raw_buf(static_cast<size_t>(read_frames * in_ch));
    std::vector<int16_t> feed_buf;
    feed_buf.reserve(static_cast<size_t>(feed_frames_16k * in_ch));
    Stereo24kTo16kDownsampler downsampler;

    // Fallback uplink accumulator when ESP-SR AFE is not loaded (e.g., empty assets partition).
    std::vector<int16_t> fallback_block;
    fallback_block.reserve(kUplinkBlockSamples);

    while (running_.load(std::memory_order_acquire)) {
        const int got = codec_->Read(raw_buf.data(), static_cast<int>(raw_buf.size()));
        if (got <= 0) {
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        const int frames = got / in_ch;

        if (muted_.load(std::memory_order_acquire)) {
            std::fill(raw_buf.begin(), raw_buf.end(), 0);
        }

        if (afe_.IsReady()) {
            if (in_rate == 24000 && in_ch == 2) {
                downsampler.Process(raw_buf.data(), static_cast<size_t>(frames), &feed_buf);
                while (feed_buf.size() >= static_cast<size_t>(feed_frames_16k * 2)) {
                    afe_.Feed(feed_buf.data());
                    feed_buf.erase(feed_buf.begin(),
                                   feed_buf.begin() + static_cast<ptrdiff_t>(feed_frames_16k * 2));
                }
            } else if (in_rate == 16000 && in_ch == 1) {
                feed_buf.insert(feed_buf.end(), raw_buf.begin(), raw_buf.begin() + frames);
                while (feed_buf.size() >= static_cast<size_t>(feed_frames_16k)) {
                    afe_.Feed(feed_buf.data());
                    feed_buf.erase(feed_buf.begin(),
                                   feed_buf.begin() + static_cast<ptrdiff_t>(feed_frames_16k));
                }
            }
        } else if (mic_streaming_.load(std::memory_order_acquire) &&
                   !muted_.load(std::memory_order_acquire)) {
            // Direct fallback without AFE (ensure 16 kHz mono matches AudioChunk header).
            auto emit_sample = [&](int16_t s) {
                fallback_block.push_back(s);
                if (fallback_block.size() >= kUplinkBlockSamples) {
                    if (!playing_live_.load(std::memory_order_acquire)) {
                        MaybeEmitSpectrum(fallback_block.data(), kUplinkBlockSamples, 16000, false);
                    }
                    if (callbacks_.on_audio_chunk) {
                        callbacks_.on_audio_chunk(fallback_block.data(), kUplinkBlockSamples,
                                                  false, std::nullopt);
                    }
                    uplink_chunks_.fetch_add(1, std::memory_order_relaxed);
                    fallback_block.clear();
                }
            };
            if (in_rate == 24000 && in_ch == 2) {
                feed_buf.clear();
                downsampler.Process(raw_buf.data(), static_cast<size_t>(frames), &feed_buf);
                for (size_t i = 0; i + 1 < feed_buf.size(); i += 2) {
                    emit_sample(feed_buf[i]);
                }
            } else {
                for (int i = 0; i < frames; ++i) {
                    emit_sample(raw_buf[static_cast<size_t>(i * in_ch)]);
                }
            }
        }
    }
}

void AudioPipeline::RunFetchLoop() {
    std::vector<int16_t> block_pcm;
    block_pcm.reserve(kUplinkBlockSamples);
    bool block_vad = false;
    double acc_raw_energy = 0.0;
    double acc_ref_energy = 0.0;
    float noise_floor_dbfs = -60.0f;

    while (running_.load(std::memory_order_acquire)) {
        // Apply deferred DuplexEchoGate reset immediately (even while idle/muted in half-duplex)
        // so echo_health keepalives never report stale S2S health after leaving full-duplex.
        if (echo_gate_reset_pending_.exchange(false, std::memory_order_acq_rel)) {
            echo_gate_.Reset();
            last_echo_health_.store(EchoHealthState::kIdle, std::memory_order_release);
            echo_degraded_ms_.store(0, std::memory_order_relaxed);
        }

        AfeFetchFrame frame;
        if (!afe_.Fetch(&frame, 100)) {
            continue;
        }

        // Track slow ambient noise floor only when idle and non-speech so wake SNR is accurate.
        if (!frame.vad_speech && !frame.wakeup_detected &&
            !playing_live_.load(std::memory_order_acquire) &&
            std::isfinite(frame.cleaned_dbfs) && frame.cleaned_dbfs > -100.0f &&
            frame.cleaned_dbfs < -25.0f) {
            noise_floor_dbfs = std::clamp(
                noise_floor_dbfs * 0.95f + frame.cleaned_dbfs * 0.05f, -85.0f, -30.0f);
        }

        // WakeNet9 detection (already gated off when muted or full-duplex S2S).
        if (frame.wakeup_detected && callbacks_.on_wake_detected) {
            const float snr_db = std::clamp(frame.cleaned_dbfs - noise_floor_dbfs, 0.0f, 60.0f);
            callbacks_.on_wake_detected(frame.cleaned_dbfs, frame.pipeline_lag_ms, snr_db);
        }

        if (!muted_.load(std::memory_order_acquire) &&
            !playing_live_.load(std::memory_order_acquire)) {
            MaybeEmitSpectrum(frame.cleaned_pcm, frame.sample_count, 16000, false);
        }

        // Strict Half-Duplex Invariant:
        // NEVER locally stop playback on non-keyword speech in half-duplex!
        // Only CoreFrame::Stop or WakeNet9/retreat keyword may interrupt playback.
        if (muted_.load(std::memory_order_acquire)) {
            block_pcm.clear();
            block_vad = false;
            acc_raw_energy = 0.0;
            acc_ref_energy = 0.0;
            continue;
        }

        if (!mic_streaming_.load(std::memory_order_acquire) &&
            !full_duplex_.load(std::memory_order_acquire)) {
            block_pcm.clear();
            block_vad = false;
            acc_raw_energy = 0.0;
            acc_ref_energy = 0.0;
            continue;
        }

        // Slice incoming AFE frames (typically 512 samples = 32 ms) across exact
        // 80 ms (1280 sample @ 16 kHz) AudioChunk boundaries so leftover tail samples
        // preserve their exact VAD flag and energy-averaged pre-AFE RMS into the next block.
        size_t offset = 0;
        while (offset < frame.sample_count) {
            const size_t need = kUplinkBlockSamples - block_pcm.size();
            const size_t take = std::min(need, frame.sample_count - offset);
            block_pcm.insert(block_pcm.end(), frame.cleaned_pcm + offset,
                             frame.cleaned_pcm + offset + take);
            block_vad = block_vad || frame.vad_speech;
            acc_raw_energy += static_cast<double>(frame.raw_mic_ms) * static_cast<double>(take);
            acc_ref_energy += static_cast<double>(frame.ref_ms) * static_cast<double>(take);
            offset += take;

            if (block_pcm.size() == kUplinkBlockSamples) {
                const bool is_full = full_duplex_.load(std::memory_order_acquire);
                std::optional<bool> echo_gated_field = std::nullopt;

                if (is_full) {
                    const double inv_n = 1.0 / static_cast<double>(kUplinkBlockSamples);
                    DuplexEchoGate::BlockInput gin;
                    gin.playback_live = playing_live_.load(std::memory_order_acquire);
                    gin.ref_rms_dbfs = MeanSquareToDbfs(acc_ref_energy * inv_n);
                    gin.raw_mic_rms_dbfs = MeanSquareToDbfs(acc_raw_energy * inv_n);
                    gin.cleaned_rms_dbfs =
                        DuplexEchoGate::ComputeRmsDbfs(block_pcm.data(), kUplinkBlockSamples);
                    gin.vad_speech = block_vad;
                    gin.cleaned_pcm = block_pcm.data();
                    gin.sample_count = kUplinkBlockSamples;

                    DuplexEchoGate::BlockDecision dec = echo_gate_.ProcessBlock(gin);
                    echo_gated_field = dec.echo_gated;

                    const EchoHealthState prev_h =
                        last_echo_health_.exchange(dec.health, std::memory_order_acq_rel);
                    echo_degraded_ms_.store(echo_gate_.degraded_ms(), std::memory_order_relaxed);
                    if (prev_h != dec.health && callbacks_.on_echo_health_changed) {
                        callbacks_.on_echo_health_changed(dec.health, echo_gate_.degraded_ms());
                    }

                    // Flush ESP32-side 160 ms pre-roll blocks before the breakthrough block
                    // when operating in Double-Talk Confirm mode (Decision A2).
                    for (const auto& pre : dec.preroll_to_flush) {
                        if (callbacks_.on_audio_chunk && !pre.empty()) {
                            callbacks_.on_audio_chunk(pre.data(), pre.size(), true, false);
                            uplink_chunks_.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                }

                if (callbacks_.on_audio_chunk) {
                    callbacks_.on_audio_chunk(block_pcm.data(), kUplinkBlockSamples, block_vad,
                                              echo_gated_field);
                }
                uplink_chunks_.fetch_add(1, std::memory_order_relaxed);

                block_pcm.clear();
                block_vad = false;
                acc_raw_energy = 0.0;
                acc_ref_energy = 0.0;
            }
        }
    }
}

void AudioPipeline::RunPlaybackLoop() {
    static constexpr size_t kWriteSliceSamples = 480;  // 20 ms @ 24 kHz for <= 20 ms StopPlay
    while (running_.load(std::memory_order_acquire)) {
        // Drain every queued block before sleeping so EndStreamPlay can never be stranded.
        PlayPcmBlock block;
        bool has_block = false;
        {
            std::lock_guard<std::mutex> lock(play_mutex_);
            if (!play_queue_.empty()) {
                block = std::move(play_queue_.front());
                const size_t popped_n = block.pcm_24k.size();
                queued_play_samples_ = (popped_n <= queued_play_samples_)
                                           ? (queued_play_samples_ - popped_n)
                                           : 0;
                play_queue_.pop_front();
                has_block = true;
            }
        }
        if (!has_block) {
            if (play_sem_ != nullptr) {
                xSemaphoreTake(play_sem_, pdMS_TO_TICKS(100));
            } else {
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            continue;
        }

        if (block.generation != play_generation_.load(std::memory_order_acquire)) {
            continue;
        }

        if (block.is_end) {
            uint64_t played_ms = 0;
            bool should_notify = false;
            {
                std::lock_guard<std::mutex> lock(play_mutex_);
                if (active_task_id_ == block.task_id &&
                    block.generation == play_generation_.load(std::memory_order_acquire)) {
                    played_ms = (active_played_samples_ * 1000ULL) / 24000ULL;
                    active_task_id_.clear();
                    active_played_samples_ = 0;
                    should_notify = true;
                }
            }
            if (should_notify) {
                playing_live_.store(false, std::memory_order_release);
                EmitZeroSpectrum(true);
                if (callbacks_.on_play_finished) {
                    callbacks_.on_play_finished(block.task_id, played_ms);
                }
            }
            continue;
        }

        if (!block.pcm_24k.empty() && codec_ != nullptr) {
            size_t offset = 0;
            while (offset < block.pcm_24k.size() &&
                   running_.load(std::memory_order_acquire) &&
                   block.generation == play_generation_.load(std::memory_order_acquire)) {
                const size_t n = std::min(kWriteSliceSamples, block.pcm_24k.size() - offset);
                MaybeEmitSpectrum(block.pcm_24k.data() + offset, n, 24000, true);
                const int written =
                    codec_->Write(block.pcm_24k.data() + offset, static_cast<int>(n));
                if (written <= 0) {
                    break;
                }
                offset += static_cast<size_t>(written);
                {
                    std::lock_guard<std::mutex> lock(play_mutex_);
                    if (active_task_id_ == block.task_id &&
                        block.generation == play_generation_.load(std::memory_order_acquire)) {
                        active_played_samples_ += static_cast<uint64_t>(written);
                    }
                }
            }
        }
    }
}

}  // namespace hm
