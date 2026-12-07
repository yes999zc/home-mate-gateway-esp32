// SPDX-License-Identifier: AGPL-3.0-only
// Pure C++17 host-testable Wi-Fi disconnect reconnect scheduling & exponential backoff.

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace hm {

inline constexpr int kMaxStaInitialRetries = 8;
inline constexpr uint32_t kInitialStaRetryDelayMs = 1000U;
inline constexpr std::array<uint32_t, 5> kReconnectBackoffScheduleMs = {
    1000U, 2000U, 5000U, 15000U, 30000U,
};

struct WifiDisconnectDecision {
    bool should_reconnect = false;
    bool request_portal = false;
    uint32_t delay_ms = 0;
    uint32_t next_backoff_attempt = 0;
};

inline constexpr uint32_t WifiReconnectBackoffDelayMs(bool ever_connected, uint32_t attempt) {
    if (!ever_connected) {
        return kInitialStaRetryDelayMs;
    }
    const uint32_t max_idx = static_cast<uint32_t>(kReconnectBackoffScheduleMs.size() - 1U);
    const uint32_t idx = (attempt > max_idx) ? max_idx : attempt;
    return kReconnectBackoffScheduleMs[idx];
}

inline constexpr WifiDisconnectDecision PlanWifiDisconnectReconnect(bool ever_connected,
                                                                      bool was_connected,
                                                                      int retry_num,
                                                                      uint32_t backoff_attempt) {
    const bool has_connected_before = ever_connected || was_connected;
    if (has_connected_before) {
        const uint32_t max_idx = static_cast<uint32_t>(kReconnectBackoffScheduleMs.size() - 1U);
        const uint32_t clamped = (backoff_attempt > max_idx) ? max_idx : backoff_attempt;
        const uint32_t next_attempt = (clamped < max_idx) ? (clamped + 1U) : max_idx;
        return WifiDisconnectDecision{
            true,
            false,
            WifiReconnectBackoffDelayMs(true, clamped),
            next_attempt,
        };
    }

    if (retry_num <= kMaxStaInitialRetries) {
        return WifiDisconnectDecision{
            true,
            false,
            kInitialStaRetryDelayMs,
            0U,
        };
    }

    return WifiDisconnectDecision{
        false,
        true,
        0U,
        0U,
    };
}

}  // namespace hm
