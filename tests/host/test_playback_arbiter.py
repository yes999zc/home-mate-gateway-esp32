#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Host C++17 (-fno-exceptions -fno-rtti) tests for DualChannelPlaybackArbiter."""

from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent.parent

HARNESS_CPP = r"""
#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "audio/playback_arbiter.h"

int main() {
    using namespace hm;

    assert(ParseAudioChannel("media") == AudioChannel::kMedia);
    assert(ParseAudioChannel("voice") == AudioChannel::kVoice);
    assert(ParseAudioChannel("") == AudioChannel::kVoice);

    // 1. Exact hm-core music + TTS interleaving scenario:
    //    media begins (48 kHz stereo) -> pre-burst chunks arrive -> voice interrupts (24 kHz mono)
    //    -> voice plays & finishes -> media resumes seamlessly without a second PlayBegin!
    {
        DualChannelPlaybackArbiter arb;
        arb.BeginStream(AudioChannel::kMedia, "music-1", 48000, 2);
        assert(arb.HasActivePlayback());
        assert(arb.HasMediaActive() && !arb.HasVoiceActive());

        // Push 2 chunks of 48 kHz stereo media (each 960 stereo frames = 1920 samples -> ~480 24k samples)
        std::vector<int16_t> media_pcm_0(1920, 1200);
        std::vector<int16_t> media_pcm_1(1920, 1400);
        bool gap = false;
        assert(arb.AcceptChunkSeq("music-1", 0, &gap) && !gap);
        assert(arb.EnqueueDecodedPcm("music-1", media_pcm_0.data(), media_pcm_0.size()));
        assert(arb.AcceptChunkSeq("music-1", 1, &gap) && !gap);
        assert(arb.EnqueueDecodedPcm("music-1", media_pcm_1.data(), media_pcm_1.size()));

        // Pop first media block and simulate partial playback (half written before TTS arrives).
        PlayPcmBlock m0;
        assert(arb.PopNextBlock(&m0));
        assert(m0.channel == AudioChannel::kMedia && m0.task_id == "music-1");
        assert(m0.pcm_24k.size() > 100);
        const size_t half = m0.pcm_24k.size() / 2;
        arb.RecordPlayedSamples(m0.channel, m0.task_id, m0.generation, half);

        // Voice TTS ("正在为你播放...") arrives on channel="voice"!
        arb.BeginStream(AudioChannel::kVoice, "tts-1", 24000, 1);
        assert(arb.HasVoiceActive() && arb.HasMediaActive());
        assert(!arb.IsBlockRunnable(m0.channel, m0.generation));

        // Playback loop requeues unwritten tail of m0 cleanly.
        arb.RequeueMediaRemainder(m0, half);

        // While voice is active (even before first voice chunk arrives), media MUST stay paused.
        PlayPcmBlock tmp;
        assert(!arb.PopNextBlock(&tmp));

        // Voice pushes 1 chunk + EndStream, while more media chunks also arrive in background!
        std::vector<int16_t> tts_pcm(480, 5000);
        assert(arb.AcceptChunkSeq("tts-1", 0, &gap) && !gap);
        assert(arb.EnqueueDecodedPcm("tts-1", tts_pcm.data(), tts_pcm.size()));
        assert(arb.EndStream("tts-1"));

        std::vector<int16_t> media_pcm_2(1920, 1600);
        assert(arb.AcceptChunkSeq("music-1", 2, &gap) && !gap);
        assert(arb.EnqueueDecodedPcm("music-1", media_pcm_2.data(), media_pcm_2.size()));
        assert(arb.EndStream("music-1"));

        // Pop must drain voice chunk first, then voice end block.
        PlayPcmBlock v0;
        assert(arb.PopNextBlock(&v0));
        assert(v0.channel == AudioChannel::kVoice && v0.task_id == "tts-1" && !v0.is_end);
        assert(v0.pcm_24k.size() == 480 && v0.pcm_24k[0] == 5000);
        arb.RecordPlayedSamples(v0.channel, v0.task_id, v0.generation, v0.pcm_24k.size());

        PlayPcmBlock v_end;
        assert(arb.PopNextBlock(&v_end));
        assert(v_end.channel == AudioChannel::kVoice && v_end.is_end);
        uint64_t tts_ms = 0;
        assert(arb.CompleteEndBlock(v_end, &tts_ms));
        assert(tts_ms == 20);  // 480 samples @ 24 kHz = 20 ms
        assert(!arb.HasVoiceActive());
        assert(arb.HasMediaActive());
        assert(arb.HasActivePlayback());

        // Immediately after voice finishes, media resumes with the requeued tail of m0, then m1, m2, end!
        PlayPcmBlock resumed;
        assert(arb.PopNextBlock(&resumed));
        assert(resumed.channel == AudioChannel::kMedia && resumed.task_id == "music-1");
        assert(resumed.pcm_24k.size() == m0.pcm_24k.size() - half);
        arb.RecordPlayedSamples(resumed.channel, resumed.task_id, resumed.generation, resumed.pcm_24k.size());

        PlayPcmBlock m1;
        assert(arb.PopNextBlock(&m1));
        assert(m1.channel == AudioChannel::kMedia && m1.task_id == "music-1" && !m1.is_end);
        arb.RecordPlayedSamples(m1.channel, m1.task_id, m1.generation, m1.pcm_24k.size());

        PlayPcmBlock m2;
        assert(arb.PopNextBlock(&m2));
        assert(m2.channel == AudioChannel::kMedia && m2.task_id == "music-1" && !m2.is_end);
        arb.RecordPlayedSamples(m2.channel, m2.task_id, m2.generation, m2.pcm_24k.size());

        PlayPcmBlock m_end;
        assert(arb.PopNextBlock(&m_end));
        assert(m_end.channel == AudioChannel::kMedia && m_end.is_end);
        uint64_t media_ms = 0;
        assert(arb.CompleteEndBlock(m_end, &media_ms));
        assert(media_ms >= 55 && media_ms <= 65);  // 3 x 20ms chunks @ 48kHz -> ~60ms @ 24kHz
        assert(!arb.HasActivePlayback());
    }

    // 2. Targeted Stop(voice_id) preserves media; Targeted Stop(media_id) preserves voice;
    //    Empty Stop("") clears both channels.
    {
        DualChannelPlaybackArbiter arb;
        arb.BeginStream(AudioChannel::kMedia, "m-2", 24000, 1);
        arb.BeginStream(AudioChannel::kVoice, "v-2", 24000, 1);
        std::vector<int16_t> samples(240, 100);
        assert(arb.EnqueueDecodedPcm("m-2", samples.data(), samples.size()));
        assert(arb.EnqueueDecodedPcm("v-2", samples.data(), samples.size()));

        // Stop media while voice is speaking -> should NOT flush DAC, voice remains active.
        auto stop_m = arb.Stop("m-2");
        assert(stop_m.matched && !stop_m.should_flush_dac);
        assert(!arb.HasMediaActive() && arb.HasVoiceActive());

        // Start new media, then stop voice -> should flush DAC, media remains active & runnable.
        arb.BeginStream(AudioChannel::kMedia, "m-3", 24000, 1);
        assert(arb.EnqueueDecodedPcm("m-3", samples.data(), samples.size()));
        auto stop_v = arb.Stop("v-2");
        assert(stop_v.matched && stop_v.should_flush_dac);
        assert(!arb.HasVoiceActive() && arb.HasMediaActive());

        PlayPcmBlock next;
        assert(arb.PopNextBlock(&next));
        assert(next.channel == AudioChannel::kMedia && next.task_id == "m-3");

        // Wildcard stop clears everything.
        arb.BeginStream(AudioChannel::kVoice, "v-3", 24000, 1);
        auto stop_all = arb.Stop("");
        assert(stop_all.matched && stop_all.should_flush_dac);
        assert(!arb.HasActivePlayback());
    }

    // 3. Unknown / stale task_id chunks are cleanly rejected without disturbing active slots.
    {
        DualChannelPlaybackArbiter arb;
        arb.BeginStream(AudioChannel::kMedia, "m-live", 24000, 1);
        std::vector<int16_t> s(100, 42);
        assert(!arb.AcceptChunkSeq("stale-task", 0));
        assert(!arb.EnqueueDecodedPcm("stale-task", s.data(), s.size()));
        assert(!arb.EndStream("stale-task"));
        assert(arb.HasMediaActive() && arb.MediaTaskId() == "m-live");
    }

    std::cout << "test_playback_arbiter: ALL PASSED\n";
    return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        src = tmp / "harness.cc"
        exe = tmp / "test_playback_arbiter"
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
