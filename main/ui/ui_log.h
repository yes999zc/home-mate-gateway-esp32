// SPDX-License-Identifier: AGPL-3.0-only
// Fixed-size 10-line UTF-8 event ring for Phase B views A/B/C.

#ifndef HM_UI_UI_LOG_H_
#define HM_UI_UI_LOG_H_

#include <cstddef>
#include <cstdint>
#include <mutex>

namespace hm {

enum class UiLogLevel : uint8_t { kInfo = 0, kWarn = 1, kError = 2 };
enum class UiLogSource : uint8_t {
    kBoot = 0,
    kStt,
    kTts,
    kState,
    kWake,
    kMute,
    kNet,
    kAudio,
    kMedia,
};

struct UiLogLine {
    uint32_t uptime_ms = 0;
    uint16_t seq = 0;
    UiLogLevel level = UiLogLevel::kInfo;
    UiLogSource source = UiLogSource::kBoot;
    char tag[8] = {};
    char text[92] = {};
    uint8_t repeat = 0;
};

class UiLog {
public:
    static UiLog& GetInstance();

    void Add(UiLogLevel level, UiLogSource source, const char* tag, const char* fmt, ...)
        __attribute__((format(printf, 5, 6)));

    size_t Snapshot(UiLogLine* out, size_t max_lines) const;
    void Clear();

private:
    UiLog() = default;
    static constexpr size_t kCapacity = 10;
    static constexpr size_t kTagLen = sizeof(UiLogLine::tag);
    static constexpr size_t kTextLen = sizeof(UiLogLine::text);

    mutable std::mutex mutex_;
    UiLogLine lines_[kCapacity];
    size_t head_ = 0;
    size_t count_ = 0;
    uint16_t next_seq_ = 1;
    struct TagRate {
        char tag[kTagLen] = {};
        uint32_t last_ms = 0;
    };
    mutable TagRate rates_[12] = {};
    uint32_t dropped_ = 0;
};

}  // namespace hm

#endif  // HM_UI_UI_LOG_H_
