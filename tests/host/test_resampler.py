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

    // 24 kHz interleaved [MIC, REF] -> 16 kHz interleaved [MIC, REF] exact 3:2 ratio + DC unity gain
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
        for (size_t i = hm::Stereo24kTo16kDownsampler::kWarmupOutputFrames; i < 512; ++i) {
            assert(out[i * 2] == 1200);
            assert(out[i * 2 + 1] == -3400);
        }
    }

    // Polyphase anti-aliasing FIR impulse response: finite support, symmetric energy,
    // and identical impulse response across MIC and REF channels (zero relative group delay).
    {
        hm::Stereo24kTo16kDownsampler ds;
        std::vector<int16_t> in(96 * 2, 0);
        in[30 * 2] = 20000;      // MIC impulse at frame 30
        in[30 * 2 + 1] = -20000; // REF inverted impulse at frame 30
        std::vector<int16_t> out;
        ds.Process(in.data(), 96, &out);
        assert(out.size() == 64 * 2);
        int16_t peak_m = 0;
        size_t peak_idx = 0;
        double sum_m = 0.0;
        for (size_t i = 0; i < 64; ++i) {
            const int16_t m = out[i * 2];
            const int16_t r = out[i * 2 + 1];
            assert(m == -r);  // Exact matched linear-phase response on MIC and REF
            sum_m += static_cast<double>(m);
            if (m > peak_m) {
                peak_m = m;
                peak_idx = i;
            }
        }
        assert(peak_m > 8000);
        assert(peak_idx >= 22 && peak_idx <= 26);
        // Integral of impulse response for 3:2 decimation is ~2/3 * input impulse amplitude.
        assert(std::abs(sum_m - (20000.0 * 2.0 / 3.0)) < 250.0);
    }

    // Frequency response: passband speech (1 kHz & 4 kHz) preserved within +-0.5 dB,
    // stopband above 16 kHz Nyquist (10 kHz & 11 kHz) attenuated > 35 dB (anti-aliasing).
    auto measure_rms = [](double freq_hz) -> double {
        hm::Stereo24kTo16kDownsampler ds;
        const size_t frames_24k = 2400;  // 100 ms @ 24 kHz
        std::vector<int16_t> in(frames_24k * 2);
        for (size_t i = 0; i < frames_24k; ++i) {
            const double t = static_cast<double>(i) / 24000.0;
            const int16_t s = static_cast<int16_t>(std::sin(2.0 * 3.14159265358979 * freq_hz * t) * 16000.0);
            in[i * 2] = s;
            in[i * 2 + 1] = s;
        }
        std::vector<int16_t> out;
        ds.Process(in.data(), frames_24k, &out);
        const size_t out_frames = out.size() / 2;
        assert(out_frames == 1600);
        double sq = 0.0;
        const size_t start = 32;
        for (size_t i = start; i < out_frames; ++i) {
            const double v = static_cast<double>(out[i * 2]);
            sq += v * v;
        }
        return std::sqrt(sq / static_cast<double>(out_frames - start));
    };

    const double ref_rms = 16000.0 / std::sqrt(2.0);
    const double db_1k = 20.0 * std::log10(measure_rms(1000.0) / ref_rms);
    const double db_4k = 20.0 * std::log10(measure_rms(4000.0) / ref_rms);
    const double db_10k = 20.0 * std::log10(std::max(measure_rms(10000.0), 1e-6) / ref_rms);
    const double db_11k = 20.0 * std::log10(std::max(measure_rms(11000.0), 1e-6) / ref_rms);
    assert(std::abs(db_1k) < 0.2);
    assert(std::abs(db_4k) < 0.5);
    assert(db_10k < -38.0);
    assert(db_11k < -50.0);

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
