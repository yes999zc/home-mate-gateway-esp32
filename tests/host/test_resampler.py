#!/usr/bin/env python3
"""Host C++ unit test for PlaybackResampler (16/22.05/24/44.1/48 kHz -> 24 kHz)
and Stereo24kTo16kDownsampler (24 kHz [MIC,REF] -> 16 kHz [MIC,REF]).
"""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent.parent

HARNESS_CPP = r"""
#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

#include "audio/resampler.h"

int main() {
    const uint32_t rates[] = {16000, 22050, 24000, 44100, 48000};
    for (uint32_t sr : rates) {
        hm::PlaybackResampler rs(24000);
        rs.Reset(sr, 1);

        // 100 ms of 440 Hz sine split across 5 chunks (verifies seamless cross-chunk phase)
        const size_t total_in = sr / 10;
        const size_t chunk_sz = total_in / 5;
        std::vector<int16_t> out;
        for (size_t c = 0; c < 5; ++c) {
            std::vector<int16_t> in(chunk_sz);
            for (size_t i = 0; i < chunk_sz; ++i) {
                const double t = static_cast<double>(c * chunk_sz + i) / static_cast<double>(sr);
                in[i] = static_cast<int16_t>(std::sin(2.0 * 3.14159265358979 * 440.0 * t) * 16000.0);
            }
            rs.Process(in.data(), in.size(), &out);
        }
        // Output should be ~2400 samples (100 ms @ 24 kHz) within +-3%
        assert(out.size() >= 2320 && out.size() <= 2480);
    }

    // Stereo 48 kHz -> mono 24 kHz
    {
        hm::PlaybackResampler rs(24000);
        rs.Reset(48000, 2);
        std::vector<int16_t> stereo(4800 * 2, 10000);  // 100 ms stereo
        std::vector<int16_t> out;
        rs.Process(stereo.data(), stereo.size(), &out);
        assert(out.size() >= 2380 && out.size() <= 2420);
        assert(out[100] == 10000);
    }

    // 24 kHz interleaved [MIC, REF] -> 16 kHz interleaved [MIC, REF] exact 3:2 ratio
    {
        hm::Stereo24kTo16kDownsampler ds;
        std::vector<int16_t> in(768 * 2);  // 768 stereo frames @ 24 kHz = 32 ms
        for (size_t i = 0; i < 768; ++i) {
            in[i * 2] = 1200;       // MIC
            in[i * 2 + 1] = -3400;  // REF
        }
        std::vector<int16_t> out;
        ds.Process(in.data(), 768, &out);
        assert(out.size() == 512 * 2);  // Exact 512 stereo frames @ 16 kHz
        for (size_t i = 0; i < 512; ++i) {
            assert(out[i * 2] == 1200);
            assert(out[i * 2 + 1] == -3400);
        }
    }

    std::cout << "test_resampler: ALL PASSED\n";
    return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory() as tmp:
        harness = Path(tmp) / "harness.cc"
        harness.write_text(HARNESS_CPP, encoding="utf-8")
        binary = Path(tmp) / "test_resampler"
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
