// SPDX-License-Identifier: AGPL-3.0-only
// Pure C++ host-testable dual-channel (voice + media) playback arbiter.
// Mirrors hm-core's two-tier audio outbound protocol:
//   - "voice" (TTS / wake_ack / prompts) preempts "media" without clearing the
//     media queue or task_id.
//   - When "voice" completes or stops, queued "media" resumes seamlessly using
//     its own independent PlaybackResampler and sequence tracking.

#ifndef HM_AUDIO_PLAYBACK_ARBITER_H_
#define HM_AUDIO_PLAYBACK_ARBITER_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "audio/resampler.h"

namespace hm {

enum class AudioChannel : uint8_t {
    kVoice = 0,
    kMedia = 1,
};

inline AudioChannel ParseAudioChannel(const std::string& channel) {
    return (channel == "media") ? AudioChannel::kMedia : AudioChannel::kVoice;
}

inline const char* AudioChannelName(AudioChannel ch) {
    return (ch == AudioChannel::kMedia) ? "media" : "voice";
}

struct PlayPcmBlock {
    AudioChannel channel = AudioChannel::kVoice;
    std::string task_id;
    uint64_t generation = 0;
    std::vector<int16_t> pcm_24k;
    bool is_end = false;
};

class DualChannelPlaybackArbiter {
public:
    static constexpr size_t kMaxVoiceQueueSamples = 24000 * 5;  // 5 s @ 24 kHz
    static constexpr size_t kMaxMediaQueueSamples = 24000 * 6;  // 6 s @ 24 kHz

    void BeginStream(AudioChannel channel, const std::string& task_id,
                     uint32_t sample_rate, uint16_t channels) {
        ChannelSlot& slot = Slot(channel);
        ++slot.generation;
        slot.queue.clear();
        slot.queued_samples = 0;
        slot.task_id = task_id;
        slot.expected_chunk_seq = 0;
        slot.played_samples = 0;
        slot.resampler.Reset(sample_rate, channels);
    }

    // Checks whether `task_id` matches an active slot, validates chunk seq, and advances
    // expected_chunk_seq. Returns false if `task_id` is not active on either channel.
    bool AcceptChunkSeq(const std::string& task_id, uint64_t seq,
                        bool* out_seq_gap = nullptr, uint64_t* out_expected = nullptr) {
        ChannelSlot* slot = FindSlotByTaskId(task_id);
        if (slot == nullptr) {
            return false;
        }
        const bool gap = (seq != slot->expected_chunk_seq);
        if (out_seq_gap != nullptr) *out_seq_gap = gap;
        if (out_expected != nullptr) *out_expected = slot->expected_chunk_seq;
        slot->expected_chunk_seq = seq + 1;
        return true;
    }

    // Resamples and enqueues PCM16 samples into the channel owning `task_id`.
    // Returns false if `task_id` is not active on either channel.
    bool EnqueueDecodedPcm(const std::string& task_id, const int16_t* samples, size_t sample_count,
                           size_t* out_dropped_blocks = nullptr, size_t* out_queued_samples = nullptr,
                           size_t* out_added_samples = nullptr) {
        if (out_dropped_blocks != nullptr) *out_dropped_blocks = 0;
        if (out_queued_samples != nullptr) *out_queued_samples = 0;
        if (out_added_samples != nullptr) *out_added_samples = 0;
        if (samples == nullptr || sample_count == 0) {
            return false;
        }
        AudioChannel ch = AudioChannel::kVoice;
        ChannelSlot* slot = FindSlotByTaskId(task_id, &ch);
        if (slot == nullptr) {
            return false;
        }

        PlayPcmBlock block;
        block.channel = ch;
        block.task_id = task_id;
        block.generation = slot->generation;
        slot->resampler.Process(samples, sample_count, &block.pcm_24k);

        const size_t add_samples = block.pcm_24k.size();
        const size_t max_samples =
            (ch == AudioChannel::kMedia) ? kMaxMediaQueueSamples : kMaxVoiceQueueSamples;
        size_t dropped = 0;
        while (!slot->queue.empty() && !slot->queue.front().is_end &&
               slot->queued_samples + add_samples > max_samples) {
            const size_t front_n = slot->queue.front().pcm_24k.size();
            slot->queued_samples =
                (front_n <= slot->queued_samples) ? (slot->queued_samples - front_n) : 0;
            slot->queue.pop_front();
            ++dropped;
        }
        slot->queued_samples += add_samples;
        slot->queue.push_back(std::move(block));

        if (out_dropped_blocks != nullptr) *out_dropped_blocks = dropped;
        if (out_queued_samples != nullptr) *out_queued_samples = slot->queued_samples;
        if (out_added_samples != nullptr) *out_added_samples = add_samples;
        return true;
    }

    bool EndStream(const std::string& task_id) {
        AudioChannel ch = AudioChannel::kVoice;
        ChannelSlot* slot = FindSlotByTaskId(task_id, &ch);
        if (slot == nullptr) {
            return false;
        }
        PlayPcmBlock end_block;
        end_block.channel = ch;
        end_block.task_id = task_id;
        end_block.generation = slot->generation;
        end_block.is_end = true;
        slot->queue.push_back(std::move(end_block));
        return true;
    }

    // Pops the highest-priority runnable block:
    //   1) Any queued voice block
    //   2) Any queued media block ONLY when no voice task is currently active
    bool PopNextBlock(PlayPcmBlock* out) {
        if (out == nullptr) {
            return false;
        }
        if (!voice_.queue.empty()) {
            *out = std::move(voice_.queue.front());
            PopUpdateQueued(voice_, out->pcm_24k.size());
            return true;
        }
        if (voice_.task_id.empty() && !media_.queue.empty()) {
            *out = std::move(media_.queue.front());
            PopUpdateQueued(media_, out->pcm_24k.size());
            return true;
        }
        return false;
    }

    // Returns true if the currently-writing block is still valid and not preempted.
    bool IsBlockRunnable(AudioChannel ch, uint64_t generation) const {
        if (Slot(ch).generation != generation) {
            return false;
        }
        if (ch == AudioChannel::kMedia && !voice_.task_id.empty()) {
            return false;
        }
        return true;
    }

    // When a media block is preempted mid-write by an incoming voice play (and media itself
    // was not stopped/replaced), put its unwritten tail back at the front of the media queue.
    void RequeueMediaRemainder(const PlayPcmBlock& block, size_t consumed_samples) {
        if (block.channel != AudioChannel::kMedia || block.is_end) {
            return;
        }
        if (media_.generation != block.generation || media_.task_id != block.task_id) {
            return;
        }
        if (consumed_samples >= block.pcm_24k.size()) {
            return;
        }
        PlayPcmBlock rem;
        rem.channel = AudioChannel::kMedia;
        rem.task_id = block.task_id;
        rem.generation = block.generation;
        rem.pcm_24k.assign(block.pcm_24k.begin() + static_cast<std::ptrdiff_t>(consumed_samples),
                           block.pcm_24k.end());
        media_.queued_samples += rem.pcm_24k.size();
        media_.queue.push_front(std::move(rem));
    }

    void RecordPlayedSamples(AudioChannel ch, const std::string& task_id,
                             uint64_t generation, uint64_t written_samples) {
        ChannelSlot& slot = Slot(ch);
        if (slot.task_id == task_id && slot.generation == generation) {
            slot.played_samples += written_samples;
        }
    }

    bool CompleteEndBlock(const PlayPcmBlock& end_block, uint64_t* out_played_ms) {
        ChannelSlot& slot = Slot(end_block.channel);
        if (slot.task_id == end_block.task_id && slot.generation == end_block.generation) {
            if (out_played_ms != nullptr) {
                *out_played_ms = (slot.played_samples * 1000ULL) / 24000ULL;
            }
            slot.task_id.clear();
            slot.played_samples = 0;
            return true;
        }
        return false;
    }

    struct StopOutcome {
        bool matched = false;
        bool should_flush_dac = false;
        uint64_t played_ms = 0;
    };

    StopOutcome Stop(const std::string& task_id) {
        StopOutcome res;
        if (task_id.empty()) {
            const bool had_any = !voice_.task_id.empty() || !media_.task_id.empty() ||
                                 !voice_.queue.empty() || !media_.queue.empty();
            res.matched = had_any;
            res.should_flush_dac = had_any;
            res.played_ms = !voice_.task_id.empty()
                                ? ((voice_.played_samples * 1000ULL) / 24000ULL)
                                : ((media_.played_samples * 1000ULL) / 24000ULL);
            ClearSlot(voice_);
            ClearSlot(media_);
            return res;
        }
        if (voice_.task_id == task_id) {
            res.matched = true;
            res.should_flush_dac = true;
            res.played_ms = (voice_.played_samples * 1000ULL) / 24000ULL;
            ClearSlot(voice_);
            return res;
        }
        if (media_.task_id == task_id) {
            res.matched = true;
            // Only flush DAC if voice is not currently speaking over media.
            res.should_flush_dac = voice_.task_id.empty();
            res.played_ms = (media_.played_samples * 1000ULL) / 24000ULL;
            ClearSlot(media_);
            return res;
        }
        return res;
    }

    void ResetAll() {
        ClearSlot(voice_);
        ClearSlot(media_);
    }

    bool HasActivePlayback() const {
        return !voice_.task_id.empty() || !media_.task_id.empty();
    }

    bool HasVoiceActive() const { return !voice_.task_id.empty(); }
    bool HasMediaActive() const { return !media_.task_id.empty(); }
    const std::string& VoiceTaskId() const { return voice_.task_id; }
    const std::string& MediaTaskId() const { return media_.task_id; }
    size_t QueuedVoiceSamples() const { return voice_.queued_samples; }
    size_t QueuedMediaSamples() const { return media_.queued_samples; }

private:
    struct ChannelSlot {
        std::string task_id;
        uint64_t generation = 0;
        uint64_t expected_chunk_seq = 0;
        uint64_t played_samples = 0;
        size_t queued_samples = 0;
        PlaybackResampler resampler{24000};
        std::deque<PlayPcmBlock> queue;
    };

    ChannelSlot& Slot(AudioChannel ch) {
        return (ch == AudioChannel::kMedia) ? media_ : voice_;
    }

    const ChannelSlot& Slot(AudioChannel ch) const {
        return (ch == AudioChannel::kMedia) ? media_ : voice_;
    }

    ChannelSlot* FindSlotByTaskId(const std::string& task_id, AudioChannel* out_ch = nullptr) {
        if (!task_id.empty() && voice_.task_id == task_id) {
            if (out_ch != nullptr) *out_ch = AudioChannel::kVoice;
            return &voice_;
        }
        if (!task_id.empty() && media_.task_id == task_id) {
            if (out_ch != nullptr) *out_ch = AudioChannel::kMedia;
            return &media_;
        }
        return nullptr;
    }

    static void PopUpdateQueued(ChannelSlot& slot, size_t popped_samples) {
        slot.queued_samples =
            (popped_samples <= slot.queued_samples) ? (slot.queued_samples - popped_samples) : 0;
        slot.queue.pop_front();
    }

    static void ClearSlot(ChannelSlot& slot) {
        ++slot.generation;
        slot.queue.clear();
        slot.queued_samples = 0;
        slot.task_id.clear();
        slot.expected_chunk_seq = 0;
        slot.played_samples = 0;
    }

    ChannelSlot voice_;
    ChannelSlot media_;
};

}  // namespace hm

#endif  // HM_AUDIO_PLAYBACK_ARBITER_H_
