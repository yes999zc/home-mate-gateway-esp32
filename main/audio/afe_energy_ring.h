// SPDX-License-Identifier: AGPL-3.0-only
// Sample-counted bounded FIFO ring aligning pre-AFE (MIC, REF) mean-square energy
// pushed in AfeEngine::Feed() with post-AFE frames popped in AfeEngine::Fetch().

#ifndef HM_AUDIO_AFE_ENERGY_RING_H_
#define HM_AUDIO_AFE_ENERGY_RING_H_

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace hm {

struct PreAfeEnergy {
    float raw_mic_ms = 0.0f;
    float ref_ms = 0.0f;
};

// Tracks pre-AFE normalized mean-square power by exact sample count rather than
// chunk count so arbitrary feed/fetch chunk ratios (e.g. 256-sample feed vs
// 512-sample fetch) stay phase-aligned, and caps queued backlog to prevent
// multi-second drift if Feed() temporarily outruns Fetch().
class PreAfeEnergyRing {
public:
    static constexpr size_t kCapacity = 64;
    // Cap buffered pre-AFE history to 384 ms @ 16 kHz (6144 samples): comfortably
    // exceeds ESP-SR AFE's internal feed-to-fetch latency while preventing stale
    // multi-second ERLE skew after startup or transient stalls.
    static constexpr size_t kMaxBufferedSamples = 6144;

    void Reset() {
        head_ = 0;
        count_ = 0;
        buffered_samples_ = 0;
        last_popped_ = PreAfeEnergy{};
    }

    void Push(uint16_t samples, float raw_mic_ms, float ref_ms) {
        if (samples == 0) {
            return;
        }
        while (count_ > 0 &&
               (count_ == kCapacity || buffered_samples_ + samples > kMaxBufferedSamples)) {
            const uint16_t drop = ring_[head_].samples;
            buffered_samples_ = (drop <= buffered_samples_) ? (buffered_samples_ - drop) : 0;
            head_ = (head_ + 1) % kCapacity;
            --count_;
        }
        const size_t tail = (head_ + count_) % kCapacity;
        ring_[tail] = Entry{samples, raw_mic_ms, ref_ms};
        ++count_;
        buffered_samples_ += samples;
    }

    PreAfeEnergy PopSamples(size_t target_samples) {
        if (target_samples == 0) {
            return last_popped_;
        }
        size_t remaining = target_samples;
        double mic_acc = 0.0;
        double ref_acc = 0.0;
        size_t consumed = 0;

        while (remaining > 0 && count_ > 0) {
            Entry& front = ring_[head_];
            const size_t take = std::min<size_t>(remaining, front.samples);
            mic_acc += static_cast<double>(front.raw_mic_ms) * static_cast<double>(take);
            ref_acc += static_cast<double>(front.ref_ms) * static_cast<double>(take);
            consumed += take;
            remaining -= take;
            front.samples = static_cast<uint16_t>(front.samples - take);
            buffered_samples_ = (take <= buffered_samples_) ? (buffered_samples_ - take) : 0;
            if (front.samples == 0) {
                head_ = (head_ + 1) % kCapacity;
                --count_;
            }
        }

        if (consumed == 0) {
            return last_popped_;
        }
        if (remaining > 0) {
            mic_acc += static_cast<double>(last_popped_.raw_mic_ms) * static_cast<double>(remaining);
            ref_acc += static_cast<double>(last_popped_.ref_ms) * static_cast<double>(remaining);
        }
        const double inv = 1.0 / static_cast<double>(target_samples);
        last_popped_.raw_mic_ms = static_cast<float>(mic_acc * inv);
        last_popped_.ref_ms = static_cast<float>(ref_acc * inv);
        return last_popped_;
    }

    size_t buffered_samples() const { return buffered_samples_; }

private:
    struct Entry {
        uint16_t samples = 0;
        float raw_mic_ms = 0.0f;
        float ref_ms = 0.0f;
    };

    std::array<Entry, kCapacity> ring_{};
    size_t head_ = 0;
    size_t count_ = 0;
    size_t buffered_samples_ = 0;
    PreAfeEnergy last_popped_{};
};

}  // namespace hm

#endif  // HM_AUDIO_AFE_ENERGY_RING_H_
