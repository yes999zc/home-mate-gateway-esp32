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

// Exact 3:2 downsampler from 24 kHz interleaved [MIC, REF] to 16 kHz interleaved
// [MIC, REF] for feeding ESP-SR AFE on fixed-24kHz full-duplex CHD I2S0.
// Every 3 input stereo frames (6 int16s) produce 2 output stereo frames (4 int16s).
class Stereo24kTo16kDownsampler {
public:
    void Reset() {
        carry_frames_ = 0;
    }

    void Process(const int16_t* in_interleaved, size_t stereo_frames,
                 std::vector<int16_t>* out_interleaved) {
        if (in_interleaved == nullptr || stereo_frames == 0 || out_interleaved == nullptr) {
            return;
        }
        out_interleaved->reserve(out_interleaved->size() + (stereo_frames * 2 / 3 + 2) * 2);

        for (size_t i = 0; i < stereo_frames; ++i) {
            buf_[carry_frames_ * 2] = in_interleaved[i * 2];
            buf_[carry_frames_ * 2 + 1] = in_interleaved[i * 2 + 1];
            ++carry_frames_;
            if (carry_frames_ == 3) {
                // Frame 0 at t = 0.0 -> sample 0
                out_interleaved->push_back(buf_[0]);
                out_interleaved->push_back(buf_[1]);
                // Frame 1 at t = 1.5 -> midpoint of sample 1 and sample 2
                const int16_t m1 = static_cast<int16_t>(
                    (static_cast<int32_t>(buf_[2]) + static_cast<int32_t>(buf_[4])) / 2);
                const int16_t r1 = static_cast<int16_t>(
                    (static_cast<int32_t>(buf_[3]) + static_cast<int32_t>(buf_[5])) / 2);
                out_interleaved->push_back(m1);
                out_interleaved->push_back(r1);
                carry_frames_ = 0;
            }
        }
    }

private:
    int16_t buf_[6] = {};
    size_t carry_frames_ = 0;
};

}  // namespace hm

#endif  // HM_AUDIO_RESAMPLER_H_
