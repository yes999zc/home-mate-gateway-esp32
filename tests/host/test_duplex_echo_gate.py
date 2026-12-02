#!/usr/bin/env python3
"""Host C++ unit test for DuplexEchoGate (both Mode A continuous healthy AEC
and Mode B 2-frame/160ms double-talk confirm + 160ms preroll + fail-closed).
"""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent.parent

HARNESS_CPP = r"""
#include <cassert>
#include <iostream>
#include <vector>

#include "audio/duplex_echo_gate.h"

int main() {
    std::vector<int16_t> speech_pcm(hm::DuplexEchoGate::kBlockSamples, 2000);
    std::vector<int16_t> quiet_pcm(hm::DuplexEchoGate::kBlockSamples, 20);

    // --- Mode A: Continuous healthy AEC (hm-core v0.4.1 default) ---
    {
        hm::DuplexEchoGate::Config cfg;
        cfg.has_hw_reference = true;
        cfg.confirm_double_talk = false;
        cfg.onset_guard_blocks = 5;
        hm::DuplexEchoGate gate(cfg);

        // Idle -> always open
        auto d = gate.ProcessBlock({false, -120.0f, -60.0f, -60.0f, false, quiet_pcm.data(), quiet_pcm.size()});
        assert(!d.echo_gated);
        assert(d.health == hm::EchoHealthState::kIdle);

        // Playback begins: first 5 blocks (400 ms) MUST be onset-guarded (echo_gated = true)
        for (int i = 0; i < 5; ++i) {
            d = gate.ProcessBlock({true, -18.0f, -20.0f, -38.0f, false, quiet_pcm.data(), quiet_pcm.size()});
            assert(d.echo_gated);
            assert(d.health == hm::EchoHealthState::kHealthy);
        }

        // Block 6+: healthy converged AEC (ERLE = 18 dB) -> continuous open (echo_gated = false)
        d = gate.ProcessBlock({true, -18.0f, -20.0f, -38.0f, false, quiet_pcm.data(), quiet_pcm.size()});
        assert(!d.echo_gated);
        assert(d.health == hm::EchoHealthState::kHealthy);

        // Simulated AEC degradation (missing ref while loud raw+cleaned mic for 4 blocks) -> fail-closed
        for (int i = 0; i < 4; ++i) {
            d = gate.ProcessBlock({true, -120.0f, -15.0f, -15.0f, false, quiet_pcm.data(), quiet_pcm.size()});
        }
        assert(d.health == hm::EchoHealthState::kDegraded);
        assert(d.echo_gated);
        assert(gate.degraded_ms() >= 80);
    }

    // --- Mode A Regression (P1-2): Quiet playback pauses & low speaker volume MUST NOT trip kDegraded ---
    {
        hm::DuplexEchoGate::Config cfg;
        cfg.has_hw_reference = true;
        cfg.confirm_double_talk = false;
        cfg.onset_guard_blocks = 2;
        hm::DuplexEchoGate gate(cfg);

        // Pass onset guard with normal playback
        for (int i = 0; i < 2; ++i) {
            auto d = gate.ProcessBlock({true, -20.0f, -22.0f, -40.0f, false, quiet_pcm.data(), quiet_pcm.size()});
            assert(d.echo_gated);
        }

        // 10 consecutive blocks of quiet TTS pause / low volume (ref < -45 dBFS, quiet ambient mic -55 dBFS)
        for (int i = 0; i < 10; ++i) {
            auto d = gate.ProcessBlock({true, -65.0f, -55.0f, -55.0f, false, quiet_pcm.data(), quiet_pcm.size()});
            assert(d.health == hm::EchoHealthState::kHealthy);
            assert(!d.echo_gated);
        }
        assert(gate.degraded_ms() == 0);

        // 10 consecutive blocks of user talking during quiet playback pause (ref < -45 dBFS, vad=true)
        for (int i = 0; i < 10; ++i) {
            auto d = gate.ProcessBlock({true, -70.0f, -20.0f, -20.0f, true, speech_pcm.data(), speech_pcm.size()});
            assert(d.health == hm::EchoHealthState::kHealthy);
            assert(!d.echo_gated);
        }
        assert(gate.degraded_ms() == 0);

        // Active loud reference with unconverged AEC (erle = 1 dB, vad=false) MUST still degrade
        hm::DuplexEchoGate::BlockDecision d;
        for (int i = 0; i < 4; ++i) {
            d = gate.ProcessBlock({true, -18.0f, -16.0f, -17.0f, false, quiet_pcm.data(), quiet_pcm.size()});
        }
        assert(d.health == hm::EchoHealthState::kDegraded);
        assert(d.echo_gated);
    }

    // --- Mode B: 2-block (160 ms) double-talk confirm + 160 ms local preroll + hangover + tail ---
    {
        hm::DuplexEchoGate::Config cfg;
        cfg.has_hw_reference = true;
        cfg.confirm_double_talk = true;
        cfg.onset_guard_blocks = 4;
        cfg.dt_confirm_blocks = 2;
        cfg.dt_hangover_blocks = 8;
        cfg.post_play_tail_blocks = 4;
        cfg.preroll_blocks = 2;
        hm::DuplexEchoGate gate(cfg);

        // Onset guard (4 blocks)
        for (int i = 0; i < 4; ++i) {
            auto d = gate.ProcessBlock({true, -18.0f, -20.0f, -40.0f, false, quiet_pcm.data(), quiet_pcm.size()});
            assert(d.echo_gated);
        }
        // Pure echo during playback stays gated
        for (int i = 0; i < 5; ++i) {
            auto d = gate.ProcessBlock({true, -18.0f, -20.0f, -42.0f, false, quiet_pcm.data(), quiet_pcm.size()});
            assert(d.echo_gated);
            assert(d.preroll_to_flush.empty());
        }
        // 1st double-talk block: still gated (waiting for 2nd consecutive block)
        auto d1 = gate.ProcessBlock({true, -18.0f, -16.0f, -24.0f, true, speech_pcm.data(), speech_pcm.size()});
        assert(d1.echo_gated);
        assert(!d1.double_talk_opened);

        // 2nd consecutive double-talk block: OPENS and flushes 2 preroll blocks (160 ms)
        auto d2 = gate.ProcessBlock({true, -18.0f, -16.0f, -22.0f, true, speech_pcm.data(), speech_pcm.size()});
        assert(!d2.echo_gated);
        assert(d2.double_talk_opened);
        assert(d2.preroll_to_flush.size() == 2);

        // Hangover keeps gate open for 8 blocks even after VAD drops
        for (int i = 0; i < 8; ++i) {
            auto dh = gate.ProcessBlock({true, -18.0f, -20.0f, -42.0f, false, quiet_pcm.data(), quiet_pcm.size()});
            assert(!dh.echo_gated);
        }
        // After hangover expires -> closes again during playback
        auto dc = gate.ProcessBlock({true, -18.0f, -20.0f, -42.0f, false, quiet_pcm.data(), quiet_pcm.size()});
        assert(dc.echo_gated);

        // Playback stops -> 4-block (320 ms) post-play reverb tail gated, then open
        for (int i = 0; i < 4; ++i) {
            auto dt = gate.ProcessBlock({false, -120.0f, -50.0f, -50.0f, false, quiet_pcm.data(), quiet_pcm.size()});
            assert(dt.echo_gated);
        }
        auto di = gate.ProcessBlock({false, -120.0f, -60.0f, -60.0f, false, quiet_pcm.data(), quiet_pcm.size()});
        assert(!di.echo_gated);
    }

    // --- Board without HW reference always fails closed during playback + tail ---
    {
        hm::DuplexEchoGate::Config cfg;
        cfg.has_hw_reference = false;
        cfg.post_play_tail_blocks = 4;
        hm::DuplexEchoGate gate(cfg);
        assert(!gate.ProcessBlock({false, -120.0f, -60.0f, -60.0f, false, nullptr, 0}).echo_gated);
        assert(gate.ProcessBlock({true, -120.0f, -20.0f, -20.0f, true, nullptr, 0}).echo_gated);
    }

    std::cout << "test_duplex_echo_gate: ALL PASSED\n";
    return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory() as tmp:
        harness = Path(tmp) / "harness.cc"
        harness.write_text(HARNESS_CPP, encoding="utf-8")
        binary = Path(tmp) / "test_gate"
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
