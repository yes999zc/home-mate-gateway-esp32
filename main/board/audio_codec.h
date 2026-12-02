// SPDX-License-Identifier: AGPL-3.0-only
// Unified AudioCodec abstraction shared across CHD Box (HW-ref duplex) and
// CubeBox / Headless (Simplex I2S) board profiles.

#ifndef HM_BOARD_AUDIO_CODEC_H_
#define HM_BOARD_AUDIO_CODEC_H_

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace hm {

class AudioCodec {
public:
    virtual ~AudioCodec() = default;

    virtual bool IsDuplex() const = 0;
    virtual bool HasHardwareReference() const = 0;
    virtual int InputSampleRate() const = 0;
    virtual int OutputSampleRate() const = 0;
    virtual int InputChannels() const = 0;  // 2 for [MIC, REF], 1 for mono

    virtual void EnableInput(bool enable) = 0;
    virtual void EnableOutput(bool enable) = 0;

    // Volume 0..100 (boards may enforce a hardware safety cap, e.g. CHD <= 65 default).
    virtual void SetOutputVolume(int volume) {
        output_volume_.store(std::clamp(volume, 0, 100), std::memory_order_relaxed);
    }
    int OutputVolume() const { return output_volume_.load(std::memory_order_relaxed); }

    // Blocking read/write of interleaved int16 samples. Returns sample count transferred.
    virtual int Read(int16_t* dest, int samples) = 0;
    virtual int Write(const int16_t* data, int samples) = 0;

    // Flush DAC output quickly (writes short silence to clear DMA ring without
    // disabling I2S0 TX on full-duplex boards where RX shares the clock).
    virtual void FlushOutput() {}

protected:
    std::atomic<int> output_volume_{65};
    std::atomic<bool> input_enabled_{false};
    std::atomic<bool> output_enabled_{false};
};

}  // namespace hm

#endif  // HM_BOARD_AUDIO_CODEC_H_
