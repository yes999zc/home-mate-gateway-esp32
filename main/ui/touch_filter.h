// SPDX-License-Identifier: AGPL-3.0-only
// Pure C++17 host-testable FT6336 raw register parser, coordinate mapper, and
// track_id-keyed stationary/blinking phantom touch filter.

#ifndef HM_UI_TOUCH_FILTER_H_
#define HM_UI_TOUCH_FILTER_H_

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace hm {

enum class Ft6336EventFlag : uint8_t {
    kPutDown = 0,
    kPutUp = 1,
    kContact = 2,
    kNoEvent = 3,
};

struct RawTouchPoint {
    uint8_t track_id = 0;
    uint16_t x = 0;
    uint16_t y = 0;
    Ft6336EventFlag event = Ft6336EventFlag::kNoEvent;
};

struct MappedTouchPoint {
    uint8_t track_id = 0;
    uint16_t x = 0;
    uint16_t y = 0;
};

struct TouchMapConfig {
    uint16_t disp_w = 480;
    uint16_t disp_h = 320;
    bool swap_xy = true;
    bool mirror_x = false;
    bool mirror_y = true;
    // Optional linear calibration on post-swap, pre-mirror axes (0/0 = 1:1 identity).
    // Hardware-measured on CHD-ESP32-S3-BOX 3.5" E350S030-D (FT6336U chip=0x64):
    // horizontal axis (raw_y) is 1:1 [0..479]; vertical axis (raw_x) spans [44..306].
    uint16_t cal_x_min = 0;
    uint16_t cal_x_max = 0;
    uint16_t cal_y_min = 44;
    uint16_t cal_y_max = 306;
};

// Parse 13 bytes read starting at FT6336 register 0x02 (TD_STATUS + 2 x 6-byte touch slots).
// Strictly masks TD_STATUS & 0x0F, caps to 2 points (FT6336U/G hardware limit),
// rejects invalid track_id (>= 0x0F), and filters out PutUp / NoEvent residual frames.
inline uint8_t ParseFt6336Registers(const uint8_t reg_02_to_0e[13],
                                    RawTouchPoint out_pts[2]) {
    if (reg_02_to_0e == nullptr || out_pts == nullptr) {
        return 0;
    }
    const uint8_t td_status = reg_02_to_0e[0] & 0x0FU;
    if (td_status == 0 || td_status > 2) {
        return 0;
    }
    uint8_t valid = 0;
    for (uint8_t i = 0; i < td_status; ++i) {
        const size_t base = 1U + static_cast<size_t>(i) * 6U;
        const uint8_t xh = reg_02_to_0e[base + 0];
        const uint8_t xl = reg_02_to_0e[base + 1];
        const uint8_t yh = reg_02_to_0e[base + 2];
        const uint8_t yl = reg_02_to_0e[base + 3];

        const auto ev = static_cast<Ft6336EventFlag>((xh >> 6) & 0x03U);
        if (ev != Ft6336EventFlag::kPutDown && ev != Ft6336EventFlag::kContact) {
            continue;
        }
        const uint8_t track_id = static_cast<uint8_t>((yh >> 4) & 0x0FU);
        if (track_id >= 0x0FU) {
            continue;
        }
        const uint16_t raw_x = static_cast<uint16_t>(((static_cast<uint16_t>(xh) & 0x0FU) << 8) | xl);
        const uint16_t raw_y = static_cast<uint16_t>(((static_cast<uint16_t>(yh) & 0x0FU) << 8) | yl);

        out_pts[valid].track_id = track_id;
        out_pts[valid].x = raw_x;
        out_pts[valid].y = raw_y;
        out_pts[valid].event = ev;
        ++valid;
    }
    return valid;
}

inline bool MapTouchToDisplay(uint16_t raw_x, uint16_t raw_y, const TouchMapConfig& cfg,
                              uint16_t* out_x, uint16_t* out_y) {
    if (out_x == nullptr || out_y == nullptr || cfg.disp_w == 0 || cfg.disp_h == 0) {
        return false;
    }
    uint16_t mx = cfg.swap_xy ? raw_y : raw_x;
    uint16_t my = cfg.swap_xy ? raw_x : raw_y;
    // Allow a small bezel overscan margin (e.g. raw_x=320..324 at bottom bezel) while
    // still rejecting corrupt 12-bit I2C reads (such as 0x0FFF = 4095).
    constexpr uint16_t kBezelOverscanPx = 32;
    if (mx >= cfg.disp_w + kBezelOverscanPx || my >= cfg.disp_h + kBezelOverscanPx) {
        return false;
    }
    if (cfg.cal_x_max > cfg.cal_x_min) {
        const int32_t span = static_cast<int32_t>(cfg.cal_x_max - cfg.cal_x_min);
        const int32_t max_out = static_cast<int32_t>(cfg.disp_w - 1U);
        const int32_t scaled =
            ((static_cast<int32_t>(mx) - static_cast<int32_t>(cfg.cal_x_min)) * max_out +
             span / 2) /
            span;
        mx = static_cast<uint16_t>(std::clamp<int32_t>(scaled, 0, max_out));
    } else if (mx >= cfg.disp_w) {
        mx = static_cast<uint16_t>(cfg.disp_w - 1U);
    }
    if (cfg.cal_y_max > cfg.cal_y_min) {
        const int32_t span = static_cast<int32_t>(cfg.cal_y_max - cfg.cal_y_min);
        const int32_t max_out = static_cast<int32_t>(cfg.disp_h - 1U);
        const int32_t scaled =
            ((static_cast<int32_t>(my) - static_cast<int32_t>(cfg.cal_y_min)) * max_out +
             span / 2) /
            span;
        my = static_cast<uint16_t>(std::clamp<int32_t>(scaled, 0, max_out));
    } else if (my >= cfg.disp_h) {
        my = static_cast<uint16_t>(cfg.disp_h - 1U);
    }
    if (cfg.mirror_x) {
        mx = static_cast<uint16_t>((cfg.disp_w - 1U) - mx);
    }
    if (cfg.mirror_y) {
        my = static_cast<uint16_t>((cfg.disp_h - 1U) - my);
    }
    *out_x = mx;
    *out_y = my;
    return true;
}

struct TouchFilterStats {
    uint32_t raw_frames = 0;
    uint32_t suppressed_points = 0;
    uint8_t locked_notches = 0;
    uint16_t primary_notch_x = 0;
    uint16_t primary_notch_y = 0;
};

// Track-ID-keyed adaptive phantom filter:
//   - Tracks each hardware contact by its FT6336 track_id (never array slot index),
//     preventing slot-promotion corruption when a phantom blinks off while a real finger
//     is pressed.
//   - Detects BOTH continuous stuck phantoms (>= 2200 ms stationary) AND intermittent/blinking
//     hardware phantom spots (>= 1200 ms accumulated stationary ON time across >= 2 pulses
//     with up to 4000 ms OFF gaps, tight <= 6 px cluster radius).
//   - Never locks out real swiping fingers (max_travel > 10 px never trains a notch) and
//     never suppresses real fingers that started outside a locked notch even if they drag
//     across the notch area.
//   - Promotes valid non-phantom fingers to output slot 0 so LVGL's single-point adapter
//     always receives real user taps.
class TouchPhantomFilter {
public:
    static constexpr size_t kMaxTrackIds = 16;
    static constexpr size_t kMaxNotches = 2;
    static constexpr int32_t kCandClusterRadiusPx = 6;
    static constexpr int32_t kLockSuppressRadiusPx = 12;
    static constexpr int32_t kStationaryTravelMaxPx = 10;
    static constexpr uint32_t kContinuousLockMs = 2200;
    static constexpr uint32_t kBlinkAccumLockMs = 1200;
    static constexpr uint32_t kBlinkGapResetMs = 4000;
    static constexpr uint32_t kNotchUnlockQuietMs = 60000;
    static constexpr uint32_t kMaxPollDtMs = 100;

    explicit TouchPhantomFilter(TouchMapConfig map_cfg = {}) : map_cfg_(map_cfg) {}

    void Reset() {
        tracks_ = {};
        notches_ = {};
        last_poll_ms_ = 0;
        has_polled_ = false;
        stats_ = {};
    }

    void SetMapConfig(TouchMapConfig map_cfg) { map_cfg_ = map_cfg; }

    // Processes raw FT6336 points at timestamp `now_ms`, writing accepted display-space points
    // into `out_pts` (promoting valid fingers to slot 0). Returns count of accepted points.
    uint8_t Filter(const RawTouchPoint* raw_pts, uint8_t raw_count, uint32_t now_ms,
                   MappedTouchPoint* out_pts, uint8_t max_out_pts) {
        const uint32_t dt_ms =
            !has_polled_ ? 20U
                         : std::min<uint32_t>(now_ms - last_poll_ms_, kMaxPollDtMs);
        last_poll_ms_ = now_ms;
        has_polled_ = true;
        if (raw_count > 0) {
            ++stats_.raw_frames;
        }

        // Mark which track_ids are present in this poll.
        std::array<bool, kMaxTrackIds> present{};
        std::array<bool, kMaxNotches> notch_seen{};

        struct CandidateMapped {
            uint8_t tid = 0;
            uint16_t mx = 0;
            uint16_t my = 0;
        };
        std::array<CandidateMapped, 4> mapped{};
        uint8_t mapped_count = 0;

        const uint8_t limit = std::min<uint8_t>(raw_count, 4);
        for (uint8_t i = 0; i < limit; ++i) {
            if (raw_pts == nullptr || raw_pts[i].track_id >= kMaxTrackIds) {
                continue;
            }
            uint16_t mx = 0;
            uint16_t my = 0;
            if (!MapTouchToDisplay(raw_pts[i].x, raw_pts[i].y, map_cfg_, &mx, &my)) {
                continue;
            }
            const uint8_t tid = raw_pts[i].track_id;
            if (present[tid]) {
                continue;  // Deduplicate malformed duplicate track_id in same frame
            }
            present[tid] = true;
            mapped[mapped_count++] = CandidateMapped{tid, mx, my};
        }

        // Release inactive track_ids cleanly.
        for (size_t tid = 0; tid < kMaxTrackIds; ++tid) {
            if (!present[tid] && tracks_[tid].active) {
                tracks_[tid].active = false;
                tracks_[tid].started_in_notch = false;
                tracks_[tid].stuck_locked = false;
            }
        }

        // Update track_id state & notch training/refresh.
        uint8_t accepted = 0;
        for (uint8_t i = 0; i < mapped_count; ++i) {
            const uint8_t tid = mapped[i].tid;
            const uint16_t mx = mapped[i].mx;
            const uint16_t my = mapped[i].my;
            TrackState& tr = tracks_[tid];

            const bool is_new_contact = !tr.active;
            if (is_new_contact) {
                tr.active = true;
                tr.start_x = mx;
                tr.start_y = my;
                tr.cur_x = mx;
                tr.cur_y = my;
                tr.stationary_since_ms = now_ms;
                tr.max_travel_px = 0;
                tr.stuck_locked = false;
                tr.started_in_notch = (FindLockedNotch(mx, my) >= 0);
            } else {
                tr.cur_x = mx;
                tr.cur_y = my;
                const int32_t travel = MaxAxisDist(mx, my, tr.start_x, tr.start_y);
                if (travel > tr.max_travel_px) {
                    tr.max_travel_px = travel;
                }
                if (travel > kStationaryTravelMaxPx) {
                    tr.stationary_since_ms = now_ms;
                }
            }

            // Refresh existing locked notches if point falls inside them.
            const int locked_idx = FindLockedNotch(mx, my);
            if (locked_idx >= 0) {
                notch_seen[static_cast<size_t>(locked_idx)] = true;
                notches_[static_cast<size_t>(locked_idx)].last_seen_ms = now_ms;
            }

            // Only truly stationary contacts (never moved > 10 px from touchdown) can train a notch.
            if (tr.max_travel_px <= kStationaryTravelMaxPx) {
                const uint32_t hold_ms = now_ms - tr.stationary_since_ms;
                const bool continuous_stuck = (hold_ms >= kContinuousLockMs);
                const int nidx = TrainOrUpdateNotch(mx, my, now_ms, dt_ms, is_new_contact,
                                                    continuous_stuck);
                if (nidx >= 0) {
                    notch_seen[static_cast<size_t>(nidx)] = true;
                    if (notches_[static_cast<size_t>(nidx)].locked &&
                        (tr.started_in_notch || continuous_stuck ||
                         MaxAxisDist(tr.start_x, tr.start_y,
                                     notches_[static_cast<size_t>(nidx)].x,
                                     notches_[static_cast<size_t>(nidx)].y) <=
                             kCandClusterRadiusPx)) {
                        tr.stuck_locked = true;
                    }
                }
            }

            // Decide whether to suppress this contact.
            const bool inside_locked = (FindLockedNotch(mx, my) >= 0);
            const bool suppress =
                tr.stuck_locked || (inside_locked && tr.started_in_notch);
            if (suppress) {
                ++stats_.suppressed_points;
                continue;
            }

            if (out_pts != nullptr && accepted < max_out_pts) {
                out_pts[accepted].track_id = tid;
                out_pts[accepted].x = mx;
                out_pts[accepted].y = my;
                ++accepted;
            }
        }

        // Expire idle candidate notches (> 4 s silent) and quiet locked notches (> 60 s silent).
        uint8_t locked_count = 0;
        uint16_t primary_x = 0;
        uint16_t primary_y = 0;
        for (size_t i = 0; i < kMaxNotches; ++i) {
            NotchSlot& n = notches_[i];
            if (!n.active) {
                continue;
            }
            if (!notch_seen[i]) {
                n.in_pulse = false;
                const uint32_t quiet_ms = now_ms - n.last_seen_ms;
                if (n.locked) {
                    if (quiet_ms >= kNotchUnlockQuietMs) {
                        n = NotchSlot{};
                        continue;
                    }
                } else if (quiet_ms > kBlinkGapResetMs) {
                    n = NotchSlot{};
                    continue;
                }
            }
            if (n.locked) {
                if (locked_count == 0) {
                    primary_x = n.x;
                    primary_y = n.y;
                }
                ++locked_count;
            }
        }
        stats_.locked_notches = locked_count;
        stats_.primary_notch_x = primary_x;
        stats_.primary_notch_y = primary_y;
        return accepted;
    }

    TouchFilterStats stats() const { return stats_; }

private:
    struct TrackState {
        bool active = false;
        bool started_in_notch = false;
        bool stuck_locked = false;
        uint16_t start_x = 0;
        uint16_t start_y = 0;
        uint16_t cur_x = 0;
        uint16_t cur_y = 0;
        uint32_t stationary_since_ms = 0;
        int32_t max_travel_px = 0;
    };

    struct NotchSlot {
        bool active = false;
        bool locked = false;
        bool in_pulse = false;
        uint16_t x = 0;
        uint16_t y = 0;
        uint32_t accum_on_ms = 0;
        uint32_t pulse_count = 0;
        uint32_t last_seen_ms = 0;
    };

    static int32_t MaxAxisDist(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2) {
        const int32_t dx = std::abs(static_cast<int32_t>(x1) - static_cast<int32_t>(x2));
        const int32_t dy = std::abs(static_cast<int32_t>(y1) - static_cast<int32_t>(y2));
        return std::max(dx, dy);
    }

    int FindLockedNotch(uint16_t mx, uint16_t my) const {
        for (size_t i = 0; i < kMaxNotches; ++i) {
            if (notches_[i].active && notches_[i].locked &&
                MaxAxisDist(mx, my, notches_[i].x, notches_[i].y) <= kLockSuppressRadiusPx) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    int TrainOrUpdateNotch(uint16_t mx, uint16_t my, uint32_t now_ms, uint32_t dt_ms,
                           bool is_new_contact, bool continuous_stuck) {
        // 1. Match an existing active notch (locked or candidate).
        for (size_t i = 0; i < kMaxNotches; ++i) {
            NotchSlot& n = notches_[i];
            if (!n.active) continue;
            const int32_t radius = n.locked ? kLockSuppressRadiusPx : kCandClusterRadiusPx;
            if (MaxAxisDist(mx, my, n.x, n.y) <= radius) {
                if (!n.in_pulse || is_new_contact) {
                    n.in_pulse = true;
                    ++n.pulse_count;
                }
                n.accum_on_ms += dt_ms;
                n.last_seen_ms = now_ms;
                if (!n.locked &&
                    (continuous_stuck ||
                     (n.accum_on_ms >= kBlinkAccumLockMs && n.pulse_count >= 2))) {
                    n.locked = true;
                }
                return static_cast<int>(i);
            }
        }

        // 2. Allocate an empty slot (or evict the oldest unlocked candidate).
        int slot_idx = -1;
        for (size_t i = 0; i < kMaxNotches; ++i) {
            if (!notches_[i].active) {
                slot_idx = static_cast<int>(i);
                break;
            }
        }
        if (slot_idx < 0) {
            uint32_t oldest_seen = UINT32_MAX;
            for (size_t i = 0; i < kMaxNotches; ++i) {
                if (!notches_[i].locked && notches_[i].last_seen_ms < oldest_seen) {
                    oldest_seen = notches_[i].last_seen_ms;
                    slot_idx = static_cast<int>(i);
                }
            }
        }
        if (slot_idx < 0) {
            return -1;
        }

        NotchSlot& n = notches_[static_cast<size_t>(slot_idx)];
        n = NotchSlot{};
        n.active = true;
        n.locked = continuous_stuck;
        n.in_pulse = true;
        n.x = mx;
        n.y = my;
        n.accum_on_ms = dt_ms;
        n.pulse_count = 1;
        n.last_seen_ms = now_ms;
        return slot_idx;
    }

    TouchMapConfig map_cfg_;
    std::array<TrackState, kMaxTrackIds> tracks_{};
    std::array<NotchSlot, kMaxNotches> notches_{};
    uint32_t last_poll_ms_ = 0;
    bool has_polled_ = false;
    TouchFilterStats stats_{};
};

}  // namespace hm

#endif  // HM_UI_TOUCH_FILTER_H_
