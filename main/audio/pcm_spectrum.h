// SPDX-License-Identifier: AGPL-3.0-only
// Pure C++17 host-testable integer Q14 Goertzel 8-band PCM audio spectrum & energy extractor.
// Zero heap allocations, zero floating-point arithmetic, zero ESP-IDF dependencies.

#ifndef HM_AUDIO_PCM_SPECTRUM_H_
#define HM_AUDIO_PCM_SPECTRUM_H_

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace hm {

struct AudioSpectrumFrame {
    std::array<uint8_t, 8> bands{};  // 0..100 (Screen 2 uses [0..6], Screen 4 uses [0..7])
    uint8_t overall_energy = 0;      // 0..100 (Screen 1 mouth sync: <18 none, >=18 mid, >=55 wide)
};

inline uint64_t Isqrt64(uint64_t n) {
    if (n <= 1ULL) {
        return n;
    }
    uint64_t op = n;
    uint64_t res = 0;
    uint64_t one = 1ULL << 62;
    while (one > op) {
        one >>= 2;
    }
    while (one != 0ULL) {
        if (op >= res + one) {
            op -= res + one;
            res = (res >> 1) + one;
        } else {
            res >>= 1;
        }
        one >>= 2;
    }
    return res;
}

inline AudioSpectrumFrame ComputePcmSpectrum8(const int16_t* pcm,
                                              size_t samples,
                                              uint32_t sample_rate_hz) {
    if (pcm == nullptr || samples == 0) {
        return {};
    }

    uint64_t sum_sq = 0;
    for (size_t i = 0; i < samples; ++i) {
        const int64_t s = static_cast<int64_t>(pcm[i]);
        sum_sq += static_cast<uint64_t>(s * s);
    }
    const uint64_t rms = Isqrt64(sum_sq / static_cast<uint64_t>(samples));
    if (rms <= 64ULL) {
        return {};
    }

    AudioSpectrumFrame out;
    out.overall_energy = static_cast<uint8_t>(std::min<uint64_t>(100ULL, Isqrt64(rms)));

    static constexpr size_t kWindow = 128;
    // Use a contiguous 128-sample slice (avoiding strided decimation aliasing).
    const size_t start = (samples > kWindow) ? ((samples - kWindow) / 2) : 0;
    const size_t win_len = std::min(samples, kWindow);

    // round(2 * cos(2 * pi * k / 128) * 16384):
    //   16 kHz (bin=125 Hz):   k={2, 4, 6, 8, 12, 18, 28, 44} -> 250..5500 Hz
    //   24 kHz (bin=187.5 Hz): k={1, 2, 4, 6, 9, 13, 20, 30}  -> 187.5..5625 Hz
    static constexpr std::array<int64_t, 8> kCoeff16k = {
        32610, 32138, 31357, 30274, 27246, 20788, 6393, -18205,
    };
    static constexpr std::array<int64_t, 8> kCoeff24k = {
        32729, 32610, 32138, 31357, 29622, 26320, 18205, 3212,
    };
    const auto& coeffs = (sample_rate_hz == 16000U) ? kCoeff16k : kCoeff24k;

    for (size_t b = 0; b < 8; ++b) {
        const int64_t c = coeffs[b];
        int64_t s1 = 0;
        int64_t s2 = 0;
        for (size_t i = 0; i < kWindow; ++i) {
            const int64_t x =
                (i < win_len) ? (static_cast<int64_t>(pcm[start + i]) / 64) : 0;
            const int64_t s0 = x + ((c * s1) / 16384) - s2;
            s2 = s1;
            s1 = s0;
        }
        const int64_t mag2 = s1 * s1 + s2 * s2 - (((c * s1) / 16384) * s2);
        const uint64_t mag = (mag2 > 0) ? Isqrt64(static_cast<uint64_t>(mag2)) : 0ULL;
        const uint64_t val = (mag <= 12ULL) ? 0ULL : ((Isqrt64(mag) * 5ULL) / 9ULL);
        out.bands[b] = static_cast<uint8_t>(std::min<uint64_t>(100ULL, val));
    }

    return out;
}

}  // namespace hm

#endif  // HM_AUDIO_PCM_SPECTRUM_H_
