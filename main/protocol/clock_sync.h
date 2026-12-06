// SPDX-License-Identifier: AGPL-3.0-only
// Pure C++ host-testable wall-clock synchronization helper for ESP32 gateway.
// Guarantees unsynced timestamps return 0 (never 1970 uptime) and applies
// bounded RTT/2 compensation on Core `time_set` with monotonic progression.

#ifndef HM_PROTOCOL_CLOCK_SYNC_H_
#define HM_PROTOCOL_CLOCK_SYNC_H_

#include <algorithm>
#include <cstdint>
#include <mutex>

namespace hm {

class WallClockSync {
public:
    static constexpr uint64_t kMinValidEpochMs = 1700000000000ULL;
    static constexpr uint64_t kMaxCompensatedRttMs = 2000ULL;

    bool IsSynced() const {
        std::lock_guard<std::mutex> lock(mu_);
        return synced_;
    }

    // Returns 0 until a valid `time_set` has anchored the wall clock.
    uint64_t NowEpochMs(int64_t mono_ms) const {
        std::lock_guard<std::mutex> lock(mu_);
        if (!synced_) {
            return 0;
        }
        const uint64_t elapsed =
            (mono_ms > anchor_mono_ms_) ? static_cast<uint64_t>(mono_ms - anchor_mono_ms_) : 0ULL;
        return anchor_epoch_ms_ + elapsed;
    }

    // Anchors wall clock from Core `time_set` with bounded `rtt_ms / 2` compensation.
    // Returns adjusted epoch ms on success, or 0 if `core_ts_ms` is invalid.
    uint64_t ApplyTimeSet(uint64_t core_ts_ms, int64_t rx_mono_ms, uint64_t rtt_ms) {
        if (core_ts_ms < kMinValidEpochMs) {
            return 0;
        }
        const uint64_t half_rtt = std::min<uint64_t>(rtt_ms, kMaxCompensatedRttMs) / 2ULL;
        const uint64_t adjusted = core_ts_ms + half_rtt;
        std::lock_guard<std::mutex> lock(mu_);
        anchor_epoch_ms_ = adjusted;
        anchor_mono_ms_ = rx_mono_ms;
        synced_ = true;
        return adjusted;
    }

    void Reset() {
        std::lock_guard<std::mutex> lock(mu_);
        synced_ = false;
        anchor_epoch_ms_ = 0;
        anchor_mono_ms_ = 0;
    }

private:
    mutable std::mutex mu_;
    bool synced_ = false;
    uint64_t anchor_epoch_ms_ = 0;
    int64_t anchor_mono_ms_ = 0;
};

}  // namespace hm

#endif  // HM_PROTOCOL_CLOCK_SYNC_H_
