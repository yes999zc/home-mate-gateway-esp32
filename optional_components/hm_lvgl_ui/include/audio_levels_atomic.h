// SPDX-License-Identifier: AGPL-3.0-only
// Lock-free, wait-free 8-band audio spectrum + energy atomic mailbox.
// Allows audio tasks (hm_cap / hm_afe / hm_play) to publish levels without DisplayLockGuard.

#ifndef HM_LVGL_UI_AUDIO_LEVELS_ATOMIC_H_
#define HM_LVGL_UI_AUDIO_LEVELS_ATOMIC_H_

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace hm {

struct AudioLevelsSnapshot {
    std::array<uint8_t, 8> bands{};
    uint8_t overall_energy = 0;
    bool from_playback = false;
};

inline uint64_t PackAudioBands(const std::array<uint8_t, 8>& bands) {
    uint64_t packed = 0;
    for (size_t i = 0; i < 8; ++i) {
        const uint8_t clamped = std::min<uint8_t>(bands[i], 100U);
        packed |= static_cast<uint64_t>(clamped) << (i * 8U);
    }
    return packed;
}

inline std::array<uint8_t, 8> UnpackAudioBands(uint64_t packed) {
    std::array<uint8_t, 8> bands{};
    for (size_t i = 0; i < 8; ++i) {
        const uint8_t raw = static_cast<uint8_t>((packed >> (i * 8U)) & 0xFFU);
        bands[i] = std::min<uint8_t>(raw, 100U);
    }
    return bands;
}

inline uint16_t PackAudioMeta(uint8_t overall_energy, bool from_playback) {
    const uint16_t energy = static_cast<uint16_t>(std::min<uint8_t>(overall_energy, 100U));
    const uint16_t pb_bit = from_playback ? 0x0100U : 0U;
    return static_cast<uint16_t>(energy | pb_bit);
}

inline void UnpackAudioMeta(uint16_t packed, uint8_t* overall_energy, bool* from_playback) {
    if (overall_energy != nullptr) {
        *overall_energy = std::min<uint8_t>(static_cast<uint8_t>(packed & 0xFFU), 100U);
    }
    if (from_playback != nullptr) {
        *from_playback = (packed & 0x0100U) != 0U;
    }
}

class AudioLevelsAtomic {
public:
    void Store(const std::array<uint8_t, 8>& bands, uint8_t overall_energy, bool from_playback) {
        packed_bands_.store(PackAudioBands(bands), std::memory_order_relaxed);
        packed_meta_.store(PackAudioMeta(overall_energy, from_playback), std::memory_order_release);
    }

    AudioLevelsSnapshot Load() const {
        AudioLevelsSnapshot snap;
        const uint16_t meta = packed_meta_.load(std::memory_order_acquire);
        const uint64_t bands = packed_bands_.load(std::memory_order_relaxed);
        snap.bands = UnpackAudioBands(bands);
        UnpackAudioMeta(meta, &snap.overall_energy, &snap.from_playback);
        return snap;
    }

private:
    std::atomic<uint64_t> packed_bands_{0};
    std::atomic<uint16_t> packed_meta_{0};
};

}  // namespace hm

#endif  // HM_LVGL_UI_AUDIO_LEVELS_ATOMIC_H_
