#!/usr/bin/env python3
"""Host C++ unit test for ICM-42607 ScreenRotationController hysteresis & debounce."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent.parent

HARNESS_CPP = r"""
#include <cassert>
#include <iostream>

#include "board/icm42607.h"

int main() {
    hm::ScreenRotationController::Config cfg;
    cfg.vertical_axis = hm::GravityAxis::kAxisY;
    cfg.rotated180_when_positive = false;
    cfg.tilt_threshold_mg = 500;
    cfg.debounce_samples = 2;
    cfg.default_rotated_180 = true;

    hm::ScreenRotationController ctrl(cfg);
    assert(ctrl.rotated_180() && ctrl.angle() == 180);

    // Boot seed: Y = -999 mg -> 180 deg (no change)
    assert(!ctrl.SeedFromAccel(0, -999, 20));
    assert(ctrl.angle() == 180);

    // Flat dead-zone (|Y| < 500 mg) -> holds current orientation
    assert(!ctrl.UpdateAccel(0, 100, 980));
    assert(!ctrl.UpdateAccel(0, -200, 960));
    assert(ctrl.angle() == 180);

    // Flip to 0 deg (+950 mg): 1st sample debounces, 2nd sample flips
    assert(!ctrl.UpdateAccel(0, 950, 10));
    assert(ctrl.angle() == 180);
    assert(ctrl.UpdateAccel(0, 960, 10));
    assert(ctrl.angle() == 0);

    // Fixed mode locks angle
    assert(ctrl.SetMode(hm::ScreenRotationMode::kFixed180));
    assert(ctrl.angle() == 180);
    assert(!ctrl.UpdateAccel(0, 980, 0));
    assert(!ctrl.UpdateAccel(0, 980, 0));
    assert(ctrl.angle() == 180);

    hm::ScreenRotationMode parsed = hm::ScreenRotationMode::kAuto;
    assert(hm::ParseRotationMode("0", &parsed) && parsed == hm::ScreenRotationMode::kFixed0);
    assert(!hm::ParseRotationMode("90", &parsed));

    std::cout << "test_chd_rotation: ALL PASSED\n";
    return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory() as tmp:
        harness = Path(tmp) / "harness.cc"
        harness.write_text(HARNESS_CPP, encoding="utf-8")
        binary = Path(tmp) / "test_rot"
        subprocess.run([
            "c++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
            "-I", str(ROOT / "main"),
            str(harness),
            "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
