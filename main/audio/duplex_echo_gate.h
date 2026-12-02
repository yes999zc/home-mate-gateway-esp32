// SPDX-License-Identifier: AGPL-3.0-only
// Pure C++ host-testable Full-Duplex S2S Hardware-Reference Echo Gate.
//
// Supports both user-confirmed operating modes (Decision A2):
//   1. Continuous Healthy AEC mode (`confirm_double_talk = false`, default):
//      - Aligned with hm-core v0.4.1 (`voice/s2s.rs::forward_audio_to_s2s`).
//      - Idle -> `echo_gated = false`.
//      - Playback onset guard (default 5 x 80 ms = 400 ms) -> `echo_gated = true`
//        while ES7210/ESP-SR AEC locks onto the new playback stream.
//      - Healthy converged AEC during playback -> `echo_gated = false` continuously.
//      - Degraded / unconverged AEC during playback -> fail-closed (`echo_gated = true`).
//   2. Double-Talk Confirm mode (`confirm_double_talk = true`):
//      - Holds `echo_gated = true` during playback until `dt_confirm_blocks` (2 x 80 ms
//        = 160 ms) consecutive near-end speech blocks pass AEC ERLE + residual + VAD.
//      - Maintains a local `preroll_blocks` (2 x 80 ms = 160 ms) PCM ring flushed on
//        breakthrough so the user's first syllable is never clipped.
//      - Holds open for `dt_hangover_blocks` (10 x 80 ms = 800 ms) and guards
//        `post_play_tail_blocks` (4 x 80 ms = 320 ms) after playback stops.

#ifndef HM_AUDIO_DUPLEX_ECHO_GATE_H_
#define HM_AUDIO_DUPLEX_ECHO_GATE_H_

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hm {

enum class EchoHealthState : uint8_t {
    kIdle = 0,
    kHealthy = 1,
    kDegraded = 2,
};

inline const char* EchoHealthToString(EchoHealthState state) {
    switch (state) {
        case EchoHealthState::kHealthy:
            return "healthy";
        case EchoHealthState::kDegraded:
            return "degraded";
        case EchoHealthState::kIdle:
        default:
            return "unknown";
    }
}

class DuplexEchoGate {
public:
    static constexpr size_t kBlockSamples = 1280;  // 80 ms @ 16 kHz mono

    struct Config {
        bool has_hw_reference = true;
        // Decision A2: false = continuous healthy AEC (hm-core v0.4.1 default),
        // true = 2-block (160 ms) double-talk confirm + 160 ms local pre-roll.
        bool confirm_double_talk = false;
        uint32_t onset_guard_blocks = 5;       // 5 x 80 ms = 400 ms (within 320..560 ms)
        uint32_t dt_confirm_blocks = 2;        // 2 x 80 ms = 160 ms consecutive DT blocks
        uint32_t dt_hangover_blocks = 10;      // 10 x 80 ms = 800 ms (within 640..960 ms)
        uint32_t post_play_tail_blocks = 4;    // 4 x 80 ms = 320 ms reverb tail
        uint32_t preroll_blocks = 2;           // 2 x 80 ms = 160 ms local pre-roll
        float min_ref_active_dbfs = -45.0f;    // HW ref considered active above this
        float min_raw_mic_for_missing_ref_dbfs = -32.0f;  // mic must be loud to flag dead HW ref
        float min_erle_healthy_db = 4.0f;      // min ERLE when pure echo to mark AEC converged
        float min_dt_cleaned_dbfs = -34.0f;    // min post-AEC speech level for DT confirm
        float max_degraded_cleaned_dbfs = -14.0f;  // residual louder than ref indicates AEC failure
        uint32_t degraded_streak_limit = 4;    // 4 x 80 ms = 320 ms uncancelled echo -> degraded
    };

    struct BlockInput {
        bool playback_live = false;
        float ref_rms_dbfs = -120.0f;       // pre-AFE ES7210 MIC3 HW reference RMS
        float raw_mic_rms_dbfs = -120.0f;   // pre-AFE ES7210 MIC1 raw RMS
        float cleaned_rms_dbfs = -120.0f;   // post-AFE AEC-cleaned RMS
        bool vad_speech = false;            // ESP-SR AFE VAD state
        const int16_t* cleaned_pcm = nullptr;
        size_t sample_count = 0;
    };

    struct BlockDecision {
        bool echo_gated = false;
        bool double_talk_opened = false;
        EchoHealthState health = EchoHealthState::kIdle;
        float erle_db = 0.0f;
        // Populated only on the exact block where `confirm_double_talk` transitions
        // from gated -> open: contains up to `preroll_blocks` older 80 ms blocks
        // to emit immediately before the current block.
        std::vector<std::vector<int16_t>> preroll_to_flush;
    };

    DuplexEchoGate() : DuplexEchoGate(Config{}) {}
    explicit DuplexEchoGate(Config cfg) : cfg_(cfg) {
        Reset();
    }

    const Config& config() const { return cfg_; }

    void SetConfirmDoubleTalk(bool enabled) {
        cfg_.confirm_double_talk = enabled;
    }

    void Reset() {
        was_playing_ = false;
        onset_remaining_ = 0;
        tail_remaining_ = 0;
        dt_streak_ = 0;
        hangover_remaining_ = 0;
        degraded_streak_ = 0;
        health_ = EchoHealthState::kIdle;
        degraded_blocks_ = 0;
        last_gated_ = false;
        preroll_ring_.clear();
    }

    EchoHealthState health() const { return health_; }
    uint64_t degraded_ms() const { return degraded_blocks_ * 80ULL; }

    static float ComputeRmsDbfs(const int16_t* pcm, size_t n) {
        if (pcm == nullptr || n == 0) {
            return -120.0f;
        }
        double sum_sq = 0.0;
        for (size_t i = 0; i < n; ++i) {
            const double s = static_cast<double>(pcm[i]);
            sum_sq += s * s;
        }
        const double rms = std::sqrt(sum_sq / static_cast<double>(n)) / 32768.0;
        if (rms <= 1e-6) {
            return -120.0f;
        }
        return std::max(-120.0f, static_cast<float>(20.0 * std::log10(rms)));
    }

    BlockDecision ProcessBlock(const BlockInput& in) {
        BlockDecision out;

        // Track playback start/stop transitions.
        if (in.playback_live && !was_playing_) {
            onset_remaining_ = cfg_.onset_guard_blocks;
            tail_remaining_ = 0;
            dt_streak_ = 0;
            hangover_remaining_ = 0;
            degraded_streak_ = 0;
        } else if (!in.playback_live && was_playing_) {
            onset_remaining_ = 0;
            tail_remaining_ = cfg_.post_play_tail_blocks;
            dt_streak_ = 0;
        }
        was_playing_ = in.playback_live;

        // If hardware lacks an AEC reference channel, fail-closed during playback+tail.
        if (!cfg_.has_hw_reference) {
            const bool active_guard = in.playback_live || tail_remaining_ > 0;
            if (!in.playback_live && tail_remaining_ > 0) {
                --tail_remaining_;
            }
            health_ = active_guard ? EchoHealthState::kDegraded : EchoHealthState::kIdle;
            if (health_ == EchoHealthState::kDegraded) {
                ++degraded_blocks_;
            }
            out.echo_gated = active_guard;
            out.health = health_;
            last_gated_ = out.echo_gated;
            return out;
        }

        // ERLE estimate (dB): how much raw mic echo was reduced by AEC.
        const float erle_db = in.raw_mic_rms_dbfs - in.cleaned_rms_dbfs;
        out.erle_db = erle_db;

        // Update AEC health telemetry while playback is live.
        if (in.playback_live) {
            const bool ref_present = in.ref_rms_dbfs >= cfg_.min_ref_active_dbfs;
            // Quiet playback pauses / low speaker volume have ref_rms < -45 dBFS and quiet mic;
            // NEVER falsely trip kDegraded on those. Only flag a missing/broken HW reference
            // when the raw & cleaned mic are simultaneously loud without near-end VAD speech.
            const bool missing_ref_while_loud =
                !ref_present && !in.vad_speech &&
                in.raw_mic_rms_dbfs >= cfg_.min_raw_mic_for_missing_ref_dbfs &&
                in.cleaned_rms_dbfs >= cfg_.min_raw_mic_for_missing_ref_dbfs;
            // Detect broken/unconverged AEC when active reference is present: zero/negative
            // echo reduction AND loud cleaned residual without VAD speech.
            const bool aec_looks_broken =
                missing_ref_while_loud ||
                (ref_present && erle_db < 1.0f &&
                 in.cleaned_rms_dbfs > cfg_.max_degraded_cleaned_dbfs && !in.vad_speech) ||
                (ref_present && erle_db < cfg_.min_erle_healthy_db && !in.vad_speech &&
                 in.cleaned_rms_dbfs > (in.ref_rms_dbfs - 3.0f));
            if (aec_looks_broken) {
                if (degraded_streak_ < 100) {
                    ++degraded_streak_;
                }
            } else {
                degraded_streak_ = 0;
            }
            if (degraded_streak_ >= cfg_.degraded_streak_limit) {
                health_ = EchoHealthState::kDegraded;
                ++degraded_blocks_;
            } else {
                health_ = EchoHealthState::kHealthy;
            }
        } else {
            degraded_streak_ = 0;
            health_ = EchoHealthState::kIdle;
        }
        out.health = health_;

        // Case 1: Idle (no playback and reverb tail expired) -> always open.
        if (!in.playback_live && tail_remaining_ == 0) {
            dt_streak_ = 0;
            hangover_remaining_ = 0;
            preroll_ring_.clear();
            out.echo_gated = false;
            last_gated_ = false;
            return out;
        }

        // Case 2: Post-playback reverb tail (playback just ended).
        if (!in.playback_live && tail_remaining_ > 0) {
            --tail_remaining_;
            if (!cfg_.confirm_double_talk) {
                // Continuous healthy AEC mode: open once playback stops.
                out.echo_gated = false;
            } else if (hangover_remaining_ > 0) {
                --hangover_remaining_;
                out.echo_gated = false;
            } else {
                out.echo_gated = true;
            }
            last_gated_ = out.echo_gated;
            return out;
        }

        // Case 3: Active playback — Onset guard absorbs initial AEC filter relock.
        if (onset_remaining_ > 0) {
            --onset_remaining_;
            PushPreroll(in.cleaned_pcm, in.sample_count);
            out.echo_gated = true;
            last_gated_ = true;
            return out;
        }

        // Case 4: Active playback — Fail-closed whenever AEC is degraded.
        if (health_ == EchoHealthState::kDegraded) {
            dt_streak_ = 0;
            hangover_remaining_ = 0;
            PushPreroll(in.cleaned_pcm, in.sample_count);
            out.echo_gated = true;
            last_gated_ = true;
            return out;
        }

        // Case 5: Active playback with healthy hardware-referenced AEC.
        if (!cfg_.confirm_double_talk) {
            // Mode A (hm-core v0.4.1 default): continuous healthy AEC uplink.
            out.echo_gated = false;
            last_gated_ = false;
            return out;
        }

        // Mode B: Double-talk confirmation (2 consecutive 80 ms blocks + hangover + pre-roll).
        const bool dt_candidate =
            in.vad_speech && (in.cleaned_rms_dbfs >= cfg_.min_dt_cleaned_dbfs);

        if (hangover_remaining_ > 0) {
            if (dt_candidate) {
                hangover_remaining_ = cfg_.dt_hangover_blocks;
            } else {
                --hangover_remaining_;
            }
            out.echo_gated = false;
            last_gated_ = false;
            return out;
        }

        if (dt_candidate) {
            ++dt_streak_;
            if (dt_streak_ >= cfg_.dt_confirm_blocks) {
                dt_streak_ = 0;
                hangover_remaining_ = cfg_.dt_hangover_blocks;
                out.echo_gated = false;
                out.double_talk_opened = true;
                if (last_gated_ && !preroll_ring_.empty()) {
                    out.preroll_to_flush = std::move(preroll_ring_);
                    preroll_ring_.clear();
                }
                last_gated_ = false;
                return out;
            }
        } else {
            dt_streak_ = 0;
        }

        PushPreroll(in.cleaned_pcm, in.sample_count);
        out.echo_gated = true;
        last_gated_ = true;
        return out;
    }

private:
    void PushPreroll(const int16_t* pcm, size_t n) {
        if (!cfg_.confirm_double_talk || cfg_.preroll_blocks == 0 || pcm == nullptr || n == 0) {
            return;
        }
        if (preroll_ring_.size() >= cfg_.preroll_blocks) {
            preroll_ring_.erase(preroll_ring_.begin());
        }
        preroll_ring_.emplace_back(pcm, pcm + n);
    }

    Config cfg_;
    bool was_playing_ = false;
    uint32_t onset_remaining_ = 0;
    uint32_t tail_remaining_ = 0;
    uint32_t dt_streak_ = 0;
    uint32_t hangover_remaining_ = 0;
    uint32_t degraded_streak_ = 0;
    EchoHealthState health_ = EchoHealthState::kIdle;
    uint64_t degraded_blocks_ = 0;
    bool last_gated_ = false;
    std::vector<std::vector<int16_t>> preroll_ring_;
};

}  // namespace hm

#endif  // HM_AUDIO_DUPLEX_ECHO_GATE_H_
