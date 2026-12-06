#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Host C++17 (-fno-exceptions -fno-rtti) & static contract tests for H2 clock_sync & H3 OTA confirm."""

from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent.parent

HARNESS_CPP = r"""
#include <atomic>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <thread>
#include <vector>

#include "protocol/clock_sync.h"

int main() {
    // 1. Unsynced clock returns 0 (never 1970 uptime)
    hm::WallClockSync clk;
    assert(!clk.IsSynced());
    assert(clk.NowEpochMs(0) == 0);
    assert(clk.NowEpochMs(9876543) == 0);

    // 2. Invalid epoch before sync is rejected without marking synced
    assert(clk.ApplyTimeSet(0, 1000, 10) == 0);
    assert(clk.ApplyTimeSet(hm::WallClockSync::kMinValidEpochMs - 1ULL, 1000, 10) == 0);
    assert(!clk.IsSynced());
    assert(clk.NowEpochMs(2000) == 0);

    // 3. Initial sync with bounded RTT/2 compensation
    const uint64_t t0 = 1796500000000ULL;
    assert(clk.ApplyTimeSet(t0, 5000, 40) == t0 + 20ULL);
    assert(clk.IsSynced());
    assert(clk.NowEpochMs(5000) == t0 + 20ULL);
    assert(clk.NowEpochMs(6500) == t0 + 1520ULL);

    // 4. Reset() clears IsSynced() and returns NowEpochMs() to 0
    clk.Reset();
    assert(!clk.IsSynced());
    assert(clk.NowEpochMs(6500) == 0);
    assert(clk.NowEpochMs(100000) == 0);

    // 5. Re-sync after Reset() cleanly establishes new anchor
    const uint64_t t1 = 1796501800000ULL;
    assert(clk.ApplyTimeSet(t1, 120000, 10) == t1 + 5ULL);
    assert(clk.IsSynced());
    assert(clk.NowEpochMs(120000) == t1 + 5ULL);
    assert(clk.NowEpochMs(125000) == t1 + 5005ULL);

    // 6. Repeated periodic ApplyTimeSet() idempotency (same epoch, advancing, slight backward slew)
    assert(clk.ApplyTimeSet(t1, 120000, 10) == t1 + 5ULL);
    assert(clk.NowEpochMs(120000) == t1 + 5ULL);
    // Advancing 30-minute periodic time_set overwrites anchor cleanly without cumulative drift
    const uint64_t t2 = t1 + 1800000ULL;
    assert(clk.ApplyTimeSet(t2, 1920000, 20) == t2 + 10ULL);
    assert(clk.NowEpochMs(1920000) == t2 + 10ULL);
    assert(clk.NowEpochMs(1921234) == t2 + 1244ULL);
    // Slight backward Core NTP correction (-250 ms) replaces anchor cleanly
    const uint64_t t3 = t2 + 1800000ULL - 250ULL;
    assert(clk.ApplyTimeSet(t3, 3720000, 0) == t3);
    assert(clk.NowEpochMs(3720000) == t3);
    assert(clk.NowEpochMs(3720500) == t3 + 500ULL);

    // 7. Invalid epoch when ALREADY synced returns 0 and preserves existing valid anchor
    assert(clk.ApplyTimeSet(123456ULL, 3721000, 10) == 0);
    assert(clk.IsSynced());
    assert(clk.NowEpochMs(3721000) == t3 + 1000ULL);

    // 8. Multi-thread concurrent ApplyTimeSet / Reset / NowEpochMs / IsSynced stress
    {
        hm::WallClockSync shared;
        std::atomic<bool> stop{false};
        std::thread writer([&]() {
            for (uint64_t i = 0; i < 4000; ++i) {
                if ((i % 7) == 0) {
                    shared.Reset();
                } else {
                    shared.ApplyTimeSet(hm::WallClockSync::kMinValidEpochMs + i * 100ULL,
                                        static_cast<int64_t>(i * 10), i % 3000);
                }
            }
            stop.store(true, std::memory_order_release);
        });
        std::vector<std::thread> readers;
        for (int r = 0; r < 2; ++r) {
            readers.emplace_back([&]() {
                int64_t mono = 0;
                while (!stop.load(std::memory_order_acquire)) {
                    (void)shared.IsSynced();
                    const uint64_t v = shared.NowEpochMs(mono);
                    assert(v == 0 || v >= hm::WallClockSync::kMinValidEpochMs);
                    mono += 3;
                }
            });
        }
        writer.join();
        for (auto& t : readers) {
            t.join();
        }
    }

    std::cout << "test_clock_sync (C++17): PASSED\n";
    return 0;
}
"""


def strip_cpp_comments(text: str) -> str:
    pattern = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*.*?\*/|//[^\n]*', re.S)
    return pattern.sub(
        lambda m: "" if m.group(0).startswith(("//", "/*")) else m.group(0),
        text,
    )


def verify_static_contracts() -> None:
    main_cc = strip_cpp_comments((ROOT / "main/main.cc").read_text(encoding="utf-8"))
    cmake = (ROOT / "main/CMakeLists.txt").read_text(encoding="utf-8")

    # H2: cbs.on_disconnected calls clock_sync_.Reset()
    m_disc = re.search(r"cbs\.on_disconnected\s*=\s*\[this\]\([^)]*\)\s*\{(.*?)\};", main_cc, re.S)
    assert m_disc is not None, "Missing cbs.on_disconnected lambda in main/main.cc"
    disc_body = m_disc.group(1)
    assert "audio_->ResetOnDisconnect();" in disc_body
    assert "clock_sync_.Reset();" in disc_body

    # H2: kTimeSet branch remains idempotent without LVGL locks or timers
    m_tset = re.search(r"case\s+hm::CoreFrameType::kTimeSet:\s*\{(.*?)break;\s*\}", main_cc, re.S)
    assert m_tset is not None, "Missing kTimeSet case in main/main.cc"
    tset_body = m_tset.group(1)
    assert "clock_sync_.ApplyTimeSet(" in tset_body
    assert "DisplayLockGuard" not in tset_body
    assert "esp_timer_create" not in tset_body

    # H3: app_update in main/CMakeLists.txt + ConfirmOtaAppValidIfPending in main/main.cc
    assert "app_update" in cmake, "app_update missing from main/CMakeLists.txt"
    assert "#include <esp_ota_ops.h>" in main_cc
    assert "esp_ota_get_state_partition(" in main_cc
    assert "esp_ota_mark_app_valid_cancel_rollback()" in main_cc

    m_run = re.search(r"void\s+Run\(\)\s*\{(.*?)while\s*\(true\)", main_cc, re.S)
    assert m_run is not None, "Could not inspect GatewayApp::Run() pre-loop init"
    run_preloop = m_run.group(1)
    nb_pos = run_preloop.find("NorthboundTaskEntry")
    ota_pos = run_preloop.find("ConfirmOtaAppValidIfPending()")
    assert nb_pos != -1 and ota_pos != -1 and nb_pos < ota_pos, (
        "ConfirmOtaAppValidIfPending() must run after subsystem + hm_nb init and before while (true)"
    )


def main() -> int:
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "test_clock_sync.cc"
        exe = Path(tmp) / "test_clock_sync"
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
                "-pthread",
                f"-I{ROOT / 'main'}",
                str(src),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)
    verify_static_contracts()
    print("test_clock_sync (static contracts): PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
