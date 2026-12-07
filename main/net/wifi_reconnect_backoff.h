// SPDX-License-Identifier: AGPL-3.0-only
// Pure C++17 host-testable Wi-Fi disconnect reconnect scheduling & exponential backoff.

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace hm {

// Extended cold-boot STA retry schedule when NVS has saved credentials so a
// whole-house power outage (router takes 60-180 s to boot) never locks the
// device into an unauthenticated open SoftAP before the router comes back up.
// Sum over 1..15 retries: 1 + 2 + 5 + 10 + 11 * 15 = 183 s (>= 180 s).
inline constexpr std::array<uint32_t, 5> kInitialStaRetryScheduleMs = {
    1000U, 2000U, 5000U, 10000U, 15000U,
};
inline constexpr int kMaxStaInitialRetries = 15;
inline constexpr uint32_t kInitialStaRetryDelayMs = kInitialStaRetryScheduleMs[0];
inline constexpr uint32_t kPortalIdleTimeoutMs = 5U * 60U * 1000U;  // 5 min no-client exit
inline constexpr std::array<uint32_t, 5> kReconnectBackoffScheduleMs = {
    1000U, 2000U, 5000U, 15000U, 30000U,
};

struct WifiDisconnectDecision {
    bool should_reconnect = false;
    bool request_portal = false;
    uint32_t delay_ms = 0;
    uint32_t next_backoff_attempt = 0;
};

inline constexpr uint32_t WifiInitialStaRetryDelayMs(int retry_num) {
    const uint32_t zero_based = (retry_num > 1) ? static_cast<uint32_t>(retry_num - 1) : 0U;
    const uint32_t max_idx = static_cast<uint32_t>(kInitialStaRetryScheduleMs.size() - 1U);
    const uint32_t idx = (zero_based > max_idx) ? max_idx : zero_based;
    return kInitialStaRetryScheduleMs[idx];
}

inline constexpr uint32_t TotalInitialStaRetryBudgetMs() {
    uint32_t total = 0U;
    for (int n = 1; n <= kMaxStaInitialRetries; ++n) {
        total += WifiInitialStaRetryDelayMs(n);
    }
    return total;
}

inline constexpr uint32_t WifiReconnectBackoffDelayMs(bool ever_connected, uint32_t attempt) {
    if (!ever_connected) {
        const uint32_t max_idx = static_cast<uint32_t>(kInitialStaRetryScheduleMs.size() - 1U);
        const uint32_t idx = (attempt > max_idx) ? max_idx : attempt;
        return kInitialStaRetryScheduleMs[idx];
    }
    const uint32_t max_idx = static_cast<uint32_t>(kReconnectBackoffScheduleMs.size() - 1U);
    const uint32_t idx = (attempt > max_idx) ? max_idx : attempt;
    return kReconnectBackoffScheduleMs[idx];
}

// Re-arm decision when esp_wifi_connect() fails synchronously (so no
// WIFI_EVENT_STA_DISCONNECTED event will fire to drive the next retry).
inline constexpr WifiDisconnectDecision PlanWifiConnectErrorRetry(bool ever_connected,
                                                                  uint32_t backoff_attempt) {
    const uint32_t max_idx = static_cast<uint32_t>(kReconnectBackoffScheduleMs.size() - 1U);
    const uint32_t clamped = (backoff_attempt > max_idx) ? max_idx : backoff_attempt;
    const uint32_t next_attempt = (clamped < max_idx) ? (clamped + 1U) : max_idx;
    return WifiDisconnectDecision{
        true,
        false,
        WifiReconnectBackoffDelayMs(ever_connected, clamped),
        next_attempt,
    };
}

// Automatically exit open SoftAP back to STA reconnect when saved NVS Wi-Fi
// credentials exist and no setup client has been connected/active for >= 5 min.
inline constexpr bool ShouldExitIdlePortal(bool portal_active,
                                           bool has_saved_credentials,
                                           uint32_t ap_clients,
                                           uint64_t idle_elapsed_ms) {
    return portal_active && has_saved_credentials && ap_clients == 0U &&
           idle_elapsed_ms >= static_cast<uint64_t>(kPortalIdleTimeoutMs);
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
            WifiInitialStaRetryDelayMs(retry_num),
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
