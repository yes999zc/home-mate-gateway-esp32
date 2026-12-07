#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Host C++17 (-fno-exceptions -fno-rtti) & static contract tests for H1 Wi-Fi reconnect backoff."""

from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent.parent

HARNESS_CPP = r"""
#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>

#include "net/wifi_reconnect_backoff.h"

int main() {
    // 1. Constants match P1-2 specification (>= 180 s cold-boot STA budget + 5 min SoftAP idle exit)
    static_assert(hm::kMaxStaInitialRetries == 15);
    static_assert(hm::kInitialStaRetryDelayMs == 1000U);
    static_assert(hm::TotalInitialStaRetryBudgetMs() >= 180000U);
    static_assert(hm::TotalInitialStaRetryBudgetMs() == 183000U);
    static_assert(hm::kPortalIdleTimeoutMs == 300000U);
    static_assert(hm::kReconnectBackoffScheduleMs.size() == 5);
    static_assert(hm::kReconnectBackoffScheduleMs[0] == 1000U);
    static_assert(hm::kReconnectBackoffScheduleMs[1] == 2000U);
    static_assert(hm::kReconnectBackoffScheduleMs[2] == 5000U);
    static_assert(hm::kReconnectBackoffScheduleMs[3] == 15000U);
    static_assert(hm::kReconnectBackoffScheduleMs[4] == 30000U);

    // 2. Direct delay helper
    assert(hm::WifiReconnectBackoffDelayMs(false, 0) == 1000U);
    assert(hm::WifiReconnectBackoffDelayMs(false, 1) == 2000U);
    assert(hm::WifiReconnectBackoffDelayMs(false, 2) == 5000U);
    assert(hm::WifiReconnectBackoffDelayMs(false, 3) == 10000U);
    assert(hm::WifiReconnectBackoffDelayMs(false, 4) == 15000U);
    assert(hm::WifiReconnectBackoffDelayMs(false, 999) == 15000U);
    assert(hm::WifiReconnectBackoffDelayMs(true, 0) == 1000U);
    assert(hm::WifiReconnectBackoffDelayMs(true, 1) == 2000U);
    assert(hm::WifiReconnectBackoffDelayMs(true, 2) == 5000U);
    assert(hm::WifiReconnectBackoffDelayMs(true, 3) == 15000U);
    assert(hm::WifiReconnectBackoffDelayMs(true, 4) == 30000U);
    assert(hm::WifiReconnectBackoffDelayMs(true, 5) == 30000U);
    assert(hm::WifiReconnectBackoffDelayMs(true, std::numeric_limits<uint32_t>::max()) == 30000U);

    // 3. Cold-boot saved credentials: n = 1..15 retries span 183 s (>= 180 s); n = 16 -> SoftAP portal
    uint32_t cold_budget = 0U;
    for (int n = 1; n <= hm::kMaxStaInitialRetries; ++n) {
        const auto d = hm::PlanWifiDisconnectReconnect(false, false, n, 0);
        assert(d.should_reconnect);
        assert(!d.request_portal);
        assert(d.delay_ms == hm::WifiInitialStaRetryDelayMs(n));
        assert(d.next_backoff_attempt == 0U);
        cold_budget += d.delay_ms;
    }
    assert(cold_budget >= 180000U);
    {
        const auto d16 = hm::PlanWifiDisconnectReconnect(false, false, hm::kMaxStaInitialRetries + 1, 0);
        assert(!d16.should_reconnect);
        assert(d16.request_portal);
        assert(d16.delay_ms == 0U);

        const auto d17 = hm::PlanWifiDisconnectReconnect(false, false, hm::kMaxStaInitialRetries + 2, 0);
        assert(!d17.should_reconnect);
        assert(d17.request_portal);
    }

    // 3b. Synchronous esp_wifi_connect() error always re-arms reconnect timer with bounded backoff
    {
        uint32_t a = 0;
        for (int i = 0; i < 6; ++i) {
            const auto r = hm::PlanWifiConnectErrorRetry(false, a);
            assert(r.should_reconnect);
            assert(!r.request_portal);
            assert(r.delay_ms >= 1000U && r.delay_ms <= 15000U);
            a = r.next_backoff_attempt;
        }
        const auto r_ever = hm::PlanWifiConnectErrorRetry(true, 4);
        assert(r_ever.should_reconnect && r_ever.delay_ms == 30000U && r_ever.next_backoff_attempt == 4U);
    }

    // 3c. SoftAP 5-minute no-client idle auto-exit policy (only when saved credentials exist)
    assert(!hm::ShouldExitIdlePortal(false, true, 0, 300000U));
    assert(!hm::ShouldExitIdlePortal(true, false, 0, 600000U));
    assert(!hm::ShouldExitIdlePortal(true, true, 1, 600000U));
    assert(!hm::ShouldExitIdlePortal(true, true, 0, 299999U));
    assert(hm::ShouldExitIdlePortal(true, true, 0, 300000U));

    // 4. Connected before (ever_connected || was_connected): exponential backoff 1s->2s->5s->15s->30s cap
    {
        uint32_t attempt = 0;
        const uint32_t expected_delays[] = {1000U, 2000U, 5000U, 15000U, 30000U, 30000U, 30000U};
        const uint32_t expected_next[] = {1U, 2U, 3U, 4U, 4U, 4U, 4U};
        for (int i = 0; i < 7; ++i) {
            const auto d = hm::PlanWifiDisconnectReconnect(true, false, i + 1, attempt);
            assert(d.should_reconnect);
            assert(!d.request_portal);
            assert(d.delay_ms == expected_delays[i]);
            assert(d.next_backoff_attempt == expected_next[i]);
            attempt = d.next_backoff_attempt;
        }

        // High retry count (>8) after ever_connected never triggers SoftAP portal.
        const auto d_high = hm::PlanWifiDisconnectReconnect(true, false, 500, attempt);
        assert(d_high.should_reconnect);
        assert(!d_high.request_portal);
        assert(d_high.delay_ms == 30000U);
        assert(d_high.next_backoff_attempt == 4U);

        // Resetting attempt back to 0 (after IP_EVENT_STA_GOT_IP / restart) restarts at 1000 ms.
        attempt = 0;
        const auto d_reset = hm::PlanWifiDisconnectReconnect(true, true, 1, attempt);
        assert(d_reset.should_reconnect);
        assert(!d_reset.request_portal);
        assert(d_reset.delay_ms == 1000U);
        assert(d_reset.next_backoff_attempt == 1U);
    }

    // 5. was_connected == true even if ever_connected == false also uses backoff and avoids portal
    {
        const auto d = hm::PlanWifiDisconnectReconnect(false, true, 20, 0);
        assert(d.should_reconnect);
        assert(!d.request_portal);
        assert(d.delay_ms == 1000U);
        assert(d.next_backoff_attempt == 1U);
    }

    // 6. Saturating upper bound on large input attempt (no uint32_t overflow)
    {
        const auto d_max =
            hm::PlanWifiDisconnectReconnect(true, false, 1, std::numeric_limits<uint32_t>::max());
        assert(d_max.should_reconnect);
        assert(!d_max.request_portal);
        assert(d_max.delay_ms == 30000U);
        assert(d_max.next_backoff_attempt == 4U);
    }

    std::cout << "test_wifi_reconnect_backoff (C++17): PASSED\n";
    return 0;
}
"""


def strip_cpp_comments(text: str) -> str:
    pattern = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*.*?\*/|//[^\n]*', re.S)
    return pattern.sub(
        lambda m: "" if m.group(0).startswith(("//", "/*")) else m.group(0),
        text,
    )


def extract_cpp_function_body(text: str, sig_pattern: str) -> str:
    m = re.search(sig_pattern, text, re.S)
    assert m is not None, f"Could not find function matching {sig_pattern!r}"
    open_brace = text.find("{", m.end() - 1)
    assert open_brace != -1, f"Missing opening brace for {sig_pattern!r}"
    depth = 0
    in_str = False
    in_char = False
    escaped = False
    for idx in range(open_brace, len(text)):
        ch = text[idx]
        if escaped:
            escaped = False
            continue
        if ch == "\\" and (in_str or in_char):
            escaped = True
            continue
        if ch == '"' and not in_char:
            in_str = not in_str
            continue
        if ch == "'" and not in_str:
            in_char = not in_char
            continue
        if in_str or in_char:
            continue
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return text[open_brace : idx + 1]
    raise AssertionError(f"Unbalanced braces for {sig_pattern!r}")


def verify_static_contracts() -> None:
    prov_h = strip_cpp_comments((ROOT / "main/net/wifi_provisioning.h").read_text(encoding="utf-8"))
    prov_cc = strip_cpp_comments((ROOT / "main/net/wifi_provisioning.cc").read_text(encoding="utf-8"))

    # Header declarations
    for needle in [
        "reconnect_backoff_attempt_",
        "timer_mutex_",
        "reconnect_timer_",
        "wifi_event_instance_",
        "ip_event_instance_",
        "ReconnectTimerCb",
    ]:
        assert needle in prov_h, f"Missing {needle} in wifi_provisioning.h"

    # ReconnectTimerCb must be completely lock-free, check !portal_active_ && !connected_,
    # and re-arm reconnect_timer_ via PlanWifiConnectErrorRetry + esp_timer_start_once on error (P1-2)
    cb_body = extract_cpp_function_body(prov_cc, r"void\s+WifiProvisioning::ReconnectTimerCb\s*\([^)]*\)\s*\{")
    for forbidden in ["timer_mutex_", "cfg_mutex_", "lock_guard", "unique_lock", "DisplayLockGuard", "ESP_ERROR_CHECK"]:
        assert forbidden not in cb_body, f"ReconnectTimerCb must not use {forbidden}"
    assert "portal_active_" in cb_body and "connected_" in cb_body and "esp_wifi_connect()" in cb_body
    assert "PlanWifiConnectErrorRetry(" in cb_body and "esp_timer_start_once(" in cb_body

    # PollPendingPortal must check ShouldExitIdlePortal and return to STA when idle (P1-2)
    poll_body = extract_cpp_function_body(
        prov_cc, r"void\s+WifiProvisioning::PollPendingPortal\s*\(\s*\)\s*\{"
    )
    assert "ShouldExitIdlePortal(" in poll_body and "StartStaOrPortal(" in poll_body

    # StartStaOrPortal: timer created before event handler registration; STA branch stops timer & resets backoff
    start_body = extract_cpp_function_body(
        prov_cc, r"bool\s+WifiProvisioning::StartStaOrPortal\s*\(.*?\)\s*\{"
    )
    timer_create_pos = start_body.find("esp_timer_create(")
    reg_pos = start_body.find("esp_event_handler_instance_register(")
    assert timer_create_pos != -1 and reg_pos != -1 and timer_create_pos < reg_pos, (
        "reconnect_timer_ must be created before registering WifiEventHandler"
    )
    assert "ESP_TIMER_TASK" in start_body
    assert "skip_unhandled_events" in start_body
    assert "esp_timer_stop_blocking(" in start_body
    assert "reconnect_backoff_attempt_.store(0" in start_body

    # WifiEventHandler: STA_START immediate, STA_DISCONNECTED uses PlanWifiDisconnectReconnect & ScheduleReconnect,
    # GOT_IP resets attempt & stops timer non-blocking
    handler_body = extract_cpp_function_body(
        prov_cc, r"void\s+WifiProvisioning::WifiEventHandler\s*\([^)]*\)\s*\{"
    )
    assert "PlanWifiDisconnectReconnect(" in handler_body
    assert "ScheduleReconnect(" in handler_body
    assert "esp_timer_stop(" in handler_body
    assert "reconnect_backoff_attempt_.store(0" in handler_body

    # EnterConfigPortal: sets portal_active_ first, then esp_timer_stop_blocking
    portal_body = extract_cpp_function_body(
        prov_cc, r"void\s+WifiProvisioning::EnterConfigPortal\s*\([^)]*\)\s*\{"
    )
    pa_pos = portal_body.find("portal_active_.exchange(true")
    stop_blk_pos = portal_body.find("esp_timer_stop_blocking(")
    assert pa_pos != -1 and stop_blk_pos != -1 and pa_pos < stop_blk_pos
    assert "reconnect_backoff_attempt_.store(0" in portal_body

    # Destructor: unregisters event handlers BEFORE esp_timer_stop_blocking & esp_timer_delete
    dtor_body = extract_cpp_function_body(prov_cc, r"WifiProvisioning::~WifiProvisioning\s*\(\s*\)\s*\{")
    unreg_pos = dtor_body.find("esp_event_handler_instance_unregister(")
    dtor_stop_pos = dtor_body.find("esp_timer_stop_blocking(")
    dtor_del_pos = dtor_body.find("esp_timer_delete(")
    assert unreg_pos != -1 and dtor_stop_pos != -1 and dtor_del_pos != -1
    assert unreg_pos < dtor_stop_pos < dtor_del_pos
    assert "reconnect_timer_ = nullptr" in dtor_body


def main() -> int:
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "test_wifi_reconnect_backoff.cc"
        exe = Path(tmp) / "test_wifi_reconnect_backoff"
        src.write_text(HARNESS_CPP, encoding="utf-8")
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-O2",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fno-exceptions",
                "-fno-rtti",
                f"-I{ROOT / 'main'}",
                str(src),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)
    verify_static_contracts()
    print("test_wifi_reconnect_backoff (static contracts): PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
