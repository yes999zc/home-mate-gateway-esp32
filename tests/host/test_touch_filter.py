#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Host C++17 (-fno-exceptions -fno-rtti) tests for FT6336 parser & TouchPhantomFilter."""

from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent.parent

HARNESS_CPP = r"""
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>

#include "ui/touch_filter.h"

namespace {

void EncodeSlot(uint8_t buf[13], int slot, uint8_t event_flag, uint16_t raw_x,
                uint8_t track_id, uint16_t raw_y) {
    const size_t base = 1U + static_cast<size_t>(slot) * 6U;
    buf[base + 0] = static_cast<uint8_t>(((event_flag & 0x03U) << 6) | ((raw_x >> 8) & 0x0FU));
    buf[base + 1] = static_cast<uint8_t>(raw_x & 0xFFU);
    buf[base + 2] = static_cast<uint8_t>(((track_id & 0x0FU) << 4) | ((raw_y >> 8) & 0x0FU));
    buf[base + 3] = static_cast<uint8_t>(raw_y & 0xFFU);
    buf[base + 4] = 0x20;
    buf[base + 5] = 0x00;
}

// Inverse of default CHD TouchMapConfig (swap_xy=true, mirror_x=false, mirror_y=true, 480x320)
void DisplayToRaw(uint16_t dx, uint16_t dy, uint16_t* raw_x, uint16_t* raw_y) {
    *raw_x = static_cast<uint16_t>(319U - dy);
    *raw_y = dx;
}

}  // namespace

int main() {
    using namespace hm;

    // 1. ParseFt6336Registers: masks TD_STATUS & 0x0F, ignores PutUp (1) & NoEvent (3), rejects tid=0xF
    {
        uint8_t reg[13] = {};
        // Upper nibble noise (0x80) + 2 points; slot 0 is PutUp (ignored), slot 1 is Contact (kept)
        reg[0] = 0x82;
        EncodeSlot(reg, 0, 1 /*PutUp*/, 100, 0, 200);
        EncodeSlot(reg, 1, 2 /*Contact*/, 150, 1, 250);
        RawTouchPoint pts[2];
        const uint8_t n = ParseFt6336Registers(reg, pts);
        assert(n == 1);
        assert(pts[0].track_id == 1 && pts[0].x == 150 && pts[0].y == 250);
        assert(pts[0].event == Ft6336EventFlag::kContact);

        // NoEvent (3) & invalid track_id (0x0F) must both be rejected.
        std::memset(reg, 0, sizeof(reg));
        reg[0] = 2;
        EncodeSlot(reg, 0, 3 /*NoEvent*/, 10, 0, 20);
        EncodeSlot(reg, 1, 0 /*PutDown*/, 10, 0x0F, 20);
        assert(ParseFt6336Registers(reg, pts) == 0);

        // Count > 2 is out of FT6336 spec -> rejected cleanly.
        reg[0] = 5;
        assert(ParseFt6336Registers(reg, pts) == 0);
    }

    // 2. Real-hardware blinking phantom at (78,160) with 2.1 s OFF gaps + concurrent real taps
    {
        TouchPhantomFilter filter;
        uint16_t ph_rx = 0, ph_ry = 0;
        DisplayToRaw(78, 160, &ph_rx, &ph_ry);

        uint32_t now = 100;
        MappedTouchPoint out[2];

        // Simulate 6 blinking cycles during boot guard (~2.8 s total): 300 ms ON / 150 ms OFF
        for (int cycle = 0; cycle < 6; ++cycle) {
            for (int step = 0; step < 10; ++step) {
                RawTouchPoint raw[1] = {{0, static_cast<uint16_t>(ph_rx + (step % 2)),
                                         static_cast<uint16_t>(ph_ry + (cycle % 2)),
                                         Ft6336EventFlag::kContact}};
                filter.Filter(raw, 1, now, out, 2);
                now += 30;
            }
            for (int off = 0; off < 5; ++off) {
                filter.Filter(nullptr, 0, now, out, 2);
                now += 30;
            }
        }
        assert(filter.stats().locked_notches == 1);

        // Survive a 2100 ms OFF gap (exceeding real hardware max 2060 ms) WITHOUT unlocking!
        for (int off = 0; off < 70; ++off) {
            filter.Filter(nullptr, 0, now, out, 2);
            now += 30;
        }
        assert(filter.stats().locked_notches == 1);

        // Phantom relights in raw slot 0 while user taps Screen 5 "陀螺吃星" tab (dx=300, dy=294 unrotated)
        // in raw slot 1 -> phantom dropped, user's real tap promoted to output slot 0!
        uint16_t tab_rx = 0, tab_ry = 0;
        DisplayToRaw(300, 294, &tab_rx, &tab_ry);
        RawTouchPoint dual[2] = {
            {0, ph_rx, ph_ry, Ft6336EventFlag::kContact},
            {1, tab_rx, tab_ry, Ft6336EventFlag::kPutDown},
        };
        uint8_t n = filter.Filter(dual, 2, now, out, 2);
        assert(n == 1);
        assert(out[0].track_id == 1 && out[0].x == 300 && out[0].y == 294);
        now += 30;

        // Next frame: phantom blinks OFF, so user's finger shifts into raw slot 0 (still track_id=1)!
        RawTouchPoint shifted[1] = {
            {1, tab_rx, tab_ry, Ft6336EventFlag::kContact},
        };
        n = filter.Filter(shifted, 1, now, out, 2);
        assert(n == 1);
        assert(out[0].track_id == 1 && out[0].x == 300 && out[0].y == 294);
        now += 30;

        // Release real finger
        assert(filter.Filter(nullptr, 0, now, out, 2) == 0);
        now += 30;

        // Real swipe starting OUTSIDE notch (20, 160) dragging RIGHT THROUGH (78, 160) -> (220, 160)
        // MUST NEVER be suppressed!
        for (uint16_t sx = 20; sx <= 220; sx += 29) {
            uint16_t rx = 0, ry = 0;
            DisplayToRaw(sx, 160, &rx, &ry);
            RawTouchPoint swipe_pt[1] = {{0, rx, ry, Ft6336EventFlag::kContact}};
            n = filter.Filter(swipe_pt, 1, now, out, 2);
            assert(n == 1 && out[0].x == sx && out[0].y == 160);
            now += 30;
        }
    }

    // 3. Normal rapid user tapping (e.g. 6 quick taps of 90 ms each on same Flappy Bird spot)
    //    MUST NOT falsely lock a phantom notch!
    {
        TouchPhantomFilter filter;
        uint16_t rx = 0, ry = 0;
        DisplayToRaw(240, 180, &rx, &ry);
        uint32_t now = 1000;
        MappedTouchPoint out[2];
        for (int tap = 0; tap < 6; ++tap) {
            for (int s = 0; s < 3; ++s) {  // 90 ms tap
                RawTouchPoint p[1] = {{0, rx, ry, Ft6336EventFlag::kContact}};
                const uint8_t n = filter.Filter(p, 1, now, out, 2);
                assert(n == 1);
                now += 30;
            }
            for (int off = 0; off < 10; ++off) {  // 300 ms between taps
                filter.Filter(nullptr, 0, now, out, 2);
                now += 30;
            }
        }
        assert(filter.stats().locked_notches == 0);
    }

    // 4. Pre-lock candidate training gap tests (kBlinkGapResetMs = 4000 ms):
    //    (a) Pulses separated by 2100 ms OFF gaps (< 4000 ms) MUST retain accumulated ON time & lock.
    //    (b) Pulses separated by 4500 ms OFF gaps (> 4000 ms) MUST reset candidate & stay unlocked.
    {
        TouchPhantomFilter filter;
        uint16_t rx = 0, ry = 0;
        DisplayToRaw(78, 160, &rx, &ry);
        uint32_t now = 100;
        MappedTouchPoint out[2];

        // 4 pulses x 360 ms ON (1440 ms >= 1200 ms) with 2100 ms OFF gaps between EVERY pulse
        for (int pulse = 0; pulse < 4; ++pulse) {
            for (int s = 0; s < 12; ++s) {  // 360 ms ON
                RawTouchPoint p[1] = {{0, rx, ry, Ft6336EventFlag::kContact}};
                filter.Filter(p, 1, now, out, 2);
                now += 30;
            }
            if (pulse < 3) {
                assert(filter.stats().locked_notches == 0);
                for (int off = 0; off < 70; ++off) {  // 2100 ms OFF (< 4000 ms)
                    filter.Filter(nullptr, 0, now, out, 2);
                    now += 30;
                }
            }
        }
        assert(filter.stats().locked_notches == 1);

        // Now verify > 4000 ms OFF gaps between short pulses reset candidate and never lock.
        filter.Reset();
        now = 100;
        for (int pulse = 0; pulse < 5; ++pulse) {
            for (int s = 0; s < 12; ++s) {  // 360 ms ON
                RawTouchPoint p[1] = {{0, rx, ry, Ft6336EventFlag::kContact}};
                filter.Filter(p, 1, now, out, 2);
                now += 30;
            }
            for (int off = 0; off < 150; ++off) {  // 4500 ms OFF (> 4000 ms)
                filter.Filter(nullptr, 0, now, out, 2);
                now += 30;
            }
        }
        assert(filter.stats().locked_notches == 0);
    }

    // 5. Continuous stuck phantom (> 2200 ms hold) locks cleanly and suppresses itself
    {
        TouchPhantomFilter filter;
        uint16_t rx = 0, ry = 0;
        DisplayToRaw(40, 40, &rx, &ry);
        uint32_t now = 100;
        MappedTouchPoint out[2];
        for (int step = 0; step < 85; ++step) {  // 2550 ms
            RawTouchPoint p[1] = {{0, rx, ry, Ft6336EventFlag::kContact}};
            filter.Filter(p, 1, now, out, 2);
            now += 30;
        }
        assert(filter.stats().locked_notches == 1);
        RawTouchPoint p[1] = {{0, rx, ry, Ft6336EventFlag::kContact}};
        assert(filter.Filter(p, 1, now, out, 2) == 0);
    }

    std::cout << "test_touch_filter: ALL PASSED\n";
    return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        src = tmp / "harness.cc"
        exe = tmp / "test_touch_filter"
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
                "-I",
                str(ROOT / "main"),
                str(src),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
