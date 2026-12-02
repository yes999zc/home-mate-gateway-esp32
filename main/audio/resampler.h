// SPDX-License-Identifier: AGPL-3.0-only
// Pure C++ host-testable PCM resampler for ESP32-S3 fixed-clock I2S pipelines.
//
// - Playback: resamples arbitrary incoming rates (16 / 22.05 / 24 / 44.1 / 48 kHz,
//   mono or stereo) to fixed 24 kHz mono for ES8311 / MAX98357A without ever
//   reconfiguring I2S0 clocks while full-duplex RX is active.
// - Capture (CHD): downsamples 24 kHz interleaved [MIC, REF] to 16 kHz interleaved
//   [MIC, REF] (exact 3:2 rational ratio) for ESP-SR AFE.

#ifndef HM_AUDIO_RESAMPLER_H_
#define HM_AUDIO_RESAMPLER_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hm {

// Streaming linear resampler from any input sample rate (8k..48k, 1 or 2 ch)
// to a fixed output sample rate (24 kHz mono). Preserves phase across chunks
// so chunk boundaries have zero clicks or pops.
class PlaybackResampler {
public:
    explicit PlaybackResampler(uint32_t out_rate = 24000) : out_rate_(out_rate) {}

    void Reset(uint32_t in_rate, uint16_t in_channels) {
        in_rate_ = in_rate > 0 ? in_rate : out_rate_;
        in_channels_ = in_channels >= 2 ? 2 : 1;
        step_fp_ = (static_cast<uint64_t>(in_rate_) << 16) / out_rate_;
        pos_fp_ = 0;
        has_prev_ = false;
        prev_sample_ = 0;
    }

    uint32_t out_rate() const { return out_rate_; }
    uint32_t in_rate() const { return in_rate_; }

    void Process(const int16_t* in_pcm, size_t total_samples, std::vector<int16_t>* out) {
        if (out == nullptr || in_pcm == nullptr || total_samples == 0) {
            return;
        }
        const size_t frames = total_samples / in_channels_;
        if (frames == 0) {
            return;
        }

        // Fast path: 24 kHz mono -> direct copy.
        if (in_rate_ == out_rate_ && in_channels_ == 1) {
            out->insert(out->end(), in_pcm, in_pcm + frames);
            prev_sample_ = in_pcm[frames - 1];
            has_prev_ = true;
            return;
        }

        // Fast path: 24 kHz stereo -> downmix to mono.
        if (in_rate_ == out_rate_ && in_channels_ == 2) {
            out->reserve(out->size() + frames);
            for (size_t i = 0; i < frames; ++i) {
                const int32_t m = (static_cast<int32_t>(in_pcm[i * 2]) +
                                   static_cast<int32_t>(in_pcm[i * 2 + 1])) /
                                  2;
                out->push_back(static_cast<int16_t>(m));
            }
            prev_sample_ = out->back();
            has_prev_ = true;
            return;
        }

        auto sample_at = [&](size_t idx) -> int16_t {
            if (in_channels_ == 1) {
                return in_pcm[idx];
            }
            return static_cast<int16_t>((static_cast<int32_t>(in_pcm[idx * 2]) +
                                         static_cast<int32_t>(in_pcm[idx * 2 + 1])) /
                                        2);
        };

        const size_t est_out =
            static_cast<size_t>((static_cast<uint64_t>(frames) * out_rate_) / in_rate_) + 4;
        out->reserve(out->size() + est_out);

        // Input virtual timeline: index 0 is prev_sample_ (when has_prev_),
        // indices 1..frames are current chunk's frames 0..frames-1.
        const uint64_t total_frames_fp =
            (static_cast<uint64_t>(has_prev_ ? frames : (frames - 1))) << 16;

        while (pos_fp_ <= total_frames_fp) {
            const size_t idx0 = static_cast<size_t>(pos_fp_ >> 16);
            const uint32_t frac = static_cast<uint32_t>(pos_fp_ & 0xFFFF);

            int32_t s0 = 0;
            int32_t s1 = 0;
            if (has_prev_) {
                s0 = (idx0 == 0) ? prev_sample_ : sample_at(idx0 - 1);
                const size_t idx1 = std::min(idx0, frames - 1);
                s1 = sample_at(idx1);
            } else {
                s0 = sample_at(idx0);
                s1 = sample_at(std::min(idx0 + 1, frames - 1));
            }

            const int32_t interp = s0 + (((s1 - s0) * static_cast<int32_t>(frac)) >> 16);
            const int32_t clamped = std::max<int32_t>(-32768, std::min<int32_t>(32767, interp));
            out->push_back(static_cast<int16_t>(clamped));

            pos_fp_ += step_fp_;
        }

        // Advance phase into the next chunk (relative to the last sample of this chunk).
        const uint64_t consume_fp =
            static_cast<uint64_t>(has_prev_ ? frames : (frames - 1)) << 16;
        if (pos_fp_ >= consume_fp) {
            pos_fp_ -= consume_fp;
        } else {
            pos_fp_ = 0;
        }
        prev_sample_ = sample_at(frames - 1);
        has_prev_ = true;
    }

private:
    uint32_t out_rate_ = 24000;
    uint32_t in_rate_ = 24000;
    uint16_t in_channels_ = 1;
    uint64_t step_fp_ = 1ULL << 16;
    uint64_t pos_fp_ = 0;
    bool has_prev_ = false;
    int16_t prev_sample_ = 0;
};

// Exact 3:2 polyphase anti-aliasing FIR downsampler from 24 kHz interleaved
// [MIC, REF] to 16 kHz interleaved [MIC, REF] for feeding ESP-SR AFE on
// fixed-24 kHz full-duplex CHD I2S0.
//
// Prototype: 27-tap linear-phase Kaiser-windowed sinc low-pass filter at 48 kHz
// (fc = 7.0 kHz, beta = 5.5), decomposed into 2 symmetric Q15 polyphase banks:
//   - Phase 0 (14 taps, center t = -6.5 input frames, exact unity DC sum = 32768)
//   - Phase 1 (13 taps, center t = -6.0 input frames, exact unity DC sum = 32768)
// Every 3 input stereo frames produce 2 output stereo frames spaced by exactly
// 1.5 input frames with identical group delay on MIC and REF (>44 dB stopband
// attenuation at >= 10 kHz, <0.05 dB passband ripple <= 4 kHz).
class Stereo24kTo16kDownsampler {
public:
    static constexpr size_t kHistoryFrames = 14;
    static constexpr size_t kWarmupOutputFrames = 10;

    void Reset() {
        phase_ = 0;
        write_idx_ = 0;
        for (size_t i = 0; i < kHistoryFrames; ++i) {
            hist_m_[i] = 0;
            hist_r_[i] = 0;
        }
    }

    void Process(const int16_t* in_interleaved, size_t stereo_frames,
                 std::vector<int16_t>* out_interleaved) {
        if (in_interleaved == nullptr || stereo_frames == 0 || out_interleaved == nullptr) {
            return;
        }
        out_interleaved->reserve(out_interleaved->size() + (stereo_frames * 2 / 3 + 2) * 2);

        for (size_t i = 0; i < stereo_frames; ++i) {
            hist_m_[write_idx_] = in_interleaved[i * 2];
            hist_r_[write_idx_] = in_interleaved[i * 2 + 1];

            if (phase_ == 0) {
                EmitPolyphase(kPhase0Taps, kPhase0Len, out_interleaved);
                phase_ = 1;
            } else if (phase_ == 1) {
                EmitPolyphase(kPhase1Taps, kPhase1Len, out_interleaved);
                phase_ = 2;
            } else {
                phase_ = 0;
            }

            write_idx_ = (write_idx_ + 1) % kHistoryFrames;
        }
    }

private:
    static constexpr size_t kPhase0Len = 14;
    static constexpr size_t kPhase1Len = 13;

    // Symmetric Q15 polyphase coefficients (exact sum = 32768 each).
    static constexpr int16_t kPhase0Taps[kPhase0Len] = {
        -23, -125, 552, 179, -2826, 2326, 16301, 16301, 2326, -2826, 179, 552, -125, -23};
    static constexpr int16_t kPhase1Taps[kPhase1Len] = {
        -101, 94, 800, -1408, -2050, 9493, 19112, 9493, -2050, -1408, 800, 94, -101};

    void EmitPolyphase(const int16_t* taps, size_t len, std::vector<int16_t>* out) const {
        int64_t acc_m = 0;
        int64_t acc_r = 0;
        size_t idx = write_idx_;
        for (size_t j = 0; j < len; ++j) {
            const int32_t c = taps[j];
            acc_m += static_cast<int64_t>(hist_m_[idx]) * c;
            acc_r += static_cast<int64_t>(hist_r_[idx]) * c;
            idx = (idx == 0) ? (kHistoryFrames - 1) : (idx - 1);
        }
        // Symmetric rounding to nearest int16 with saturation.
        const int64_t rm = (acc_m >= 0) ? ((acc_m + 16384) >> 15) : -((-acc_m + 16384) >> 15);
        const int64_t rr = (acc_r >= 0) ? ((acc_r + 16384) >> 15) : -((-acc_r + 16384) >> 15);
        out->push_back(static_cast<int16_t>(std::clamp<int64_t>(rm, -32768, 32767)));
        out->push_back(static_cast<int16_t>(std::clamp<int64_t>(rr, -32768, 32767)));
    }

    int16_t hist_m_[kHistoryFrames] = {};
    int16_t hist_r_[kHistoryFrames] = {};
    size_t write_idx_ = 0;
    uint8_t phase_ = 0;
};

}  // namespace hm

#endif  // HM_AUDIO_RESAMPLER_H_
