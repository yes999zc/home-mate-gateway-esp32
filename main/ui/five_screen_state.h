// SPDX-License-Identifier: AGPL-3.0-only
// Pure host-testable C++17 state machines, persona logic, power policy,
// and Screen 5 mini-game physics for the CHD 480x320 five-screen UI.

#ifndef HM_UI_FIVE_SCREEN_STATE_H_
#define HM_UI_FIVE_SCREEN_STATE_H_

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace hm {

// --- Five-Screen Navigation & NVS Page State --------------------------------

enum class FiveScreenPage : uint8_t {
    kAnimeTheater = 0,
    kAnimePop = 1,
    kPaperClock = 2,
    kCyberDeck = 3,
    kArcadeLab = 4,
};

static constexpr uint8_t kFiveScreenCount = 5;

inline FiveScreenPage SanitizeFiveScreenPage(int32_t raw_page) {
    if (raw_page >= 0 && raw_page < static_cast<int32_t>(kFiveScreenCount)) {
        return static_cast<FiveScreenPage>(raw_page);
    }
    return FiveScreenPage::kAnimeTheater;
}

inline const char* FiveScreenPageName(FiveScreenPage page) {
    switch (page) {
        case FiveScreenPage::kAnimeTheater:
            return "anime_theater";
        case FiveScreenPage::kAnimePop:
            return "anime_pop";
        case FiveScreenPage::kPaperClock:
            return "paper_clock";
        case FiveScreenPage::kCyberDeck:
            return "cyber_deck";
        case FiveScreenPage::kArcadeLab:
            return "arcade_lab";
        default:
            return "anime_theater";
    }
}

class FiveScreenNav {
public:
    static constexpr int32_t kMinSwipeDx = 36;
    static constexpr uint64_t kSwipeDebounceMs = 180ULL;

    enum class SwipeDir : int8_t {
        kNone = 0,
        kPrev = -1,
        kNext = 1,
    };

    explicit FiveScreenNav(int32_t initial_nvs_page = 0, bool wrap = true)
        : page_(SanitizeFiveScreenPage(initial_nvs_page)), wrap_(wrap) {}

    static SwipeDir ClassifySwipe(int32_t dx, int32_t dy) {
        const int64_t abs_dx = std::abs(static_cast<int64_t>(dx));
        const int64_t abs_dy = std::abs(static_cast<int64_t>(dy));
        if (abs_dx < static_cast<int64_t>(kMinSwipeDx)) {
            return SwipeDir::kNone;
        }
        // Accept natural thumb-arc horizontal swipes (|dx| > 1.25 * |dy|, ~±38.7 deg cone).
        if ((abs_dx * 4) <= (abs_dy * 5)) {
            return SwipeDir::kNone;
        }
        return (dx < 0) ? SwipeDir::kNext : SwipeDir::kPrev;
    }

    bool HandleSwipe(int32_t dx, int32_t dy, uint64_t now_ms) {
        const SwipeDir dir = ClassifySwipe(dx, dy);
        if (dir == SwipeDir::kNone) {
            return false;
        }
        if (IsDebounced(now_ms)) {
            return false;
        }
        const int32_t cur = static_cast<int32_t>(page_);
        const int32_t count = static_cast<int32_t>(kFiveScreenCount);
        int32_t next = cur + static_cast<int32_t>(dir);
        if (wrap_) {
            next = (next % count + count) % count;
        } else {
            next = std::clamp<int32_t>(next, 0, count - 1);
        }
        if (next == cur) {
            return false;
        }
        page_ = static_cast<FiveScreenPage>(next);
        has_switched_ = true;
        last_switch_ms_ = now_ms;
        return true;
    }

    bool SetPage(FiveScreenPage page, uint64_t now_ms, bool bypass_debounce = false) {
        if (!bypass_debounce && IsDebounced(now_ms)) {
            return false;
        }
        const FiveScreenPage target = SanitizeFiveScreenPage(static_cast<int32_t>(page));
        if (target == page_) {
            return false;
        }
        page_ = target;
        has_switched_ = true;
        last_switch_ms_ = now_ms;
        return true;
    }

    void RestoreFromNvs(int32_t raw_nvs_page) {
        page_ = SanitizeFiveScreenPage(raw_nvs_page);
        has_switched_ = false;
        last_switch_ms_ = 0;
    }

    void SetWrap(bool wrap) { wrap_ = wrap; }

    FiveScreenPage page() const { return page_; }
    uint8_t page_index() const { return static_cast<uint8_t>(page_); }
    bool wrap() const { return wrap_; }
    uint64_t last_switch_ms() const { return last_switch_ms_; }

private:
    bool IsDebounced(uint64_t now_ms) const {
        if (!has_switched_) {
            return false;
        }
        if (now_ms < last_switch_ms_) {
            return true;
        }
        return (now_ms - last_switch_ms_) < kSwipeDebounceMs;
    }

    FiveScreenPage page_ = FiveScreenPage::kAnimeTheater;
    bool wrap_ = true;
    bool has_switched_ = false;
    uint64_t last_switch_ms_ = 0;
};

// --- XiaoRui-chan Persona State & Expression Controller ---------------------

enum class XiaoRuiVoiceState : uint8_t {
    kIdle = 0,
    kListening = 1,
    kWake = 2,
    kThinking = 3,
    kSpeaking = 4,
    kMusic = 5,
    kMuted = 6,
    kError = 7,
};

enum class XiaoRuiPose : uint8_t {
    kIdle = 0,
    kSpeak = 1,
    kMusicThink = 2,
    kSleep = 3,
};

enum class XiaoRuiDiffExpression : uint8_t {
    kNone = 0,
    kBlink = 1,
    kListen = 2,
    kMouthMid = 3,
    kMouthWide = 4,
    kBlush = 5,
    kDizzy = 6,
    kWink = 7,
};

inline XiaoRuiVoiceState ParseXiaoRuiVoiceState(const std::string& raw) {
    if (raw == "listening") return XiaoRuiVoiceState::kListening;
    if (raw == "wake") return XiaoRuiVoiceState::kWake;
    if (raw == "thinking") return XiaoRuiVoiceState::kThinking;
    if (raw == "speaking") return XiaoRuiVoiceState::kSpeaking;
    if (raw == "music") return XiaoRuiVoiceState::kMusic;
    if (raw == "muted") return XiaoRuiVoiceState::kMuted;
    if (raw == "error") return XiaoRuiVoiceState::kError;
    return XiaoRuiVoiceState::kIdle;
}

inline const char* XiaoRuiVoiceStateToString(XiaoRuiVoiceState state) {
    switch (state) {
        case XiaoRuiVoiceState::kIdle:
            return "idle";
        case XiaoRuiVoiceState::kListening:
            return "listening";
        case XiaoRuiVoiceState::kWake:
            return "wake";
        case XiaoRuiVoiceState::kThinking:
            return "thinking";
        case XiaoRuiVoiceState::kSpeaking:
            return "speaking";
        case XiaoRuiVoiceState::kMusic:
            return "music";
        case XiaoRuiVoiceState::kMuted:
            return "muted";
        case XiaoRuiVoiceState::kError:
            return "error";
        default:
            return "idle";
    }
}

class XiaoRuiPersonaController {
public:
    static constexpr uint32_t kBlinkMinMs = 3200U;
    static constexpr uint32_t kBlinkMaxMs = 5200U;
    static constexpr uint32_t kBlinkDurationMs = 150U;
    static constexpr uint32_t kBlushDurationMs = 2000U;
    static constexpr uint32_t kDizzyDurationMs = 2500U;
    static constexpr uint32_t kDizzyCooldownMs = 3000U;
    static constexpr int32_t kShakeDeltaMgThreshold = 850;
    static constexpr uint32_t kShakePairWindowMs = 1200U;
    static constexpr uint32_t kWinkDurationMs = 1200U;
    static constexpr uint8_t kMouthMidThreshold = 18U;
    static constexpr uint8_t kMouthWideThreshold = 55U;

    explicit XiaoRuiPersonaController(uint32_t seed = 0x5A17C0DEu) : lcg_state_(seed) {}

    void SetAssistantState(const std::string& raw_state) {
        voice_state_ = ParseXiaoRuiVoiceState(raw_state);
    }

    void SetVoiceState(XiaoRuiVoiceState state) { voice_state_ = state; }

    void SetMuted(bool muted) { muted_ = muted; }

    void SetAudioEnergy(uint8_t energy_0_to_100) {
        audio_energy_ = std::min<uint8_t>(energy_0_to_100, 100U);
    }

    void TriggerHeadPat(uint64_t now_ms) {
        blush_until_ms_ = now_ms + static_cast<uint64_t>(kBlushDurationMs);
    }

    void TriggerBodyPoke(uint64_t now_ms) {
        poke_until_ms_ = now_ms + 1800ULL;
        wink_until_ms_ = std::max<uint64_t>(wink_until_ms_, now_ms + 1200ULL);
    }

    void TriggerCaptureWink(uint64_t now_ms, uint32_t duration_ms = kWinkDurationMs) {
        wink_until_ms_ = now_ms + static_cast<uint64_t>(duration_ms);
    }

    bool OnImuAccel(int16_t ax_mg, int16_t ay_mg, int16_t az_mg, uint64_t now_ms) {
        const float ax = static_cast<float>(ax_mg);
        const float ay = static_cast<float>(ay_mg);
        const float az = static_cast<float>(az_mg);
        const float mag = std::sqrt(ax * ax + ay * ay + az * az);
        const bool spike = std::fabs(mag - 1000.0f) > static_cast<float>(kShakeDeltaMgThreshold);

        if (has_shake_hit_ &&
            (now_ms < first_shake_ms_ ||
             (now_ms - first_shake_ms_) > static_cast<uint64_t>(kShakePairWindowMs))) {
            has_shake_hit_ = false;
        }

        if (!spike || is_dizzy(now_ms) || is_in_dizzy_cooldown(now_ms)) {
            return false;
        }

        if (!has_shake_hit_) {
            has_shake_hit_ = true;
            first_shake_ms_ = now_ms;
            return false;
        }

        has_shake_hit_ = false;
        dizzy_until_ms_ = now_ms + static_cast<uint64_t>(kDizzyDurationMs);
        dizzy_cooldown_until_ms_ = dizzy_until_ms_ + static_cast<uint64_t>(kDizzyCooldownMs);
        return true;
    }

    void Tick(uint64_t now_ms) {
        if (!blink_initialized_) {
            blink_initialized_ = true;
            next_blink_ms_ = now_ms + static_cast<uint64_t>(NextBlinkIntervalMs());
            return;
        }
        if (now_ms >= next_blink_ms_) {
            blink_until_ms_ = now_ms + static_cast<uint64_t>(kBlinkDurationMs);
            next_blink_ms_ = now_ms + static_cast<uint64_t>(NextBlinkIntervalMs());
        }
    }

    XiaoRuiVoiceState effective_voice_state() const {
        return muted_ ? XiaoRuiVoiceState::kMuted : voice_state_;
    }

    bool is_muted() const { return effective_voice_state() == XiaoRuiVoiceState::kMuted; }
    uint8_t audio_energy() const { return audio_energy_; }

    bool is_winking(uint64_t now_ms) const { return now_ms < wink_until_ms_; }
    bool is_poked(uint64_t now_ms) const { return now_ms < poke_until_ms_; }
    bool is_dizzy(uint64_t now_ms) const { return now_ms < dizzy_until_ms_; }
    bool is_in_dizzy_cooldown(uint64_t now_ms) const {
        return (now_ms >= dizzy_until_ms_) && (now_ms < dizzy_cooldown_until_ms_);
    }
    bool is_blushing(uint64_t now_ms) const { return now_ms < blush_until_ms_; }
    bool is_blinking(uint64_t now_ms) const { return now_ms < blink_until_ms_; }

    XiaoRuiPose current_pose(uint64_t now_ms) const {
        if (is_winking(now_ms) || is_dizzy(now_ms) || is_blushing(now_ms)) {
            return XiaoRuiPose::kIdle;
        }
        switch (effective_voice_state()) {
            case XiaoRuiVoiceState::kSpeaking:
                return XiaoRuiPose::kSpeak;
            case XiaoRuiVoiceState::kThinking:
            case XiaoRuiVoiceState::kMusic:
                return XiaoRuiPose::kMusicThink;
            case XiaoRuiVoiceState::kMuted:
                return XiaoRuiPose::kSleep;
            case XiaoRuiVoiceState::kIdle:
            case XiaoRuiVoiceState::kListening:
            case XiaoRuiVoiceState::kWake:
            case XiaoRuiVoiceState::kError:
            default:
                return XiaoRuiPose::kIdle;
        }
    }

    XiaoRuiDiffExpression current_diff(uint64_t now_ms) const {
        if (is_winking(now_ms)) {
            return XiaoRuiDiffExpression::kWink;
        }
        if (is_dizzy(now_ms)) {
            return XiaoRuiDiffExpression::kDizzy;
        }
        if (is_blushing(now_ms)) {
            return XiaoRuiDiffExpression::kBlush;
        }
        const XiaoRuiVoiceState st = effective_voice_state();
        if (st == XiaoRuiVoiceState::kMuted) {
            return XiaoRuiDiffExpression::kNone;
        }
        if (st == XiaoRuiVoiceState::kSpeaking) {
            if (audio_energy_ >= kMouthWideThreshold) {
                return XiaoRuiDiffExpression::kMouthWide;
            }
            if (audio_energy_ >= kMouthMidThreshold) {
                return XiaoRuiDiffExpression::kMouthMid;
            }
            return XiaoRuiDiffExpression::kNone;
        }
        if (is_blinking(now_ms)) {
            return XiaoRuiDiffExpression::kBlink;
        }
        if (st == XiaoRuiVoiceState::kListening || st == XiaoRuiVoiceState::kWake) {
            return XiaoRuiDiffExpression::kListen;
        }
        return XiaoRuiDiffExpression::kNone;
    }

private:
    uint32_t NextBlinkIntervalMs() {
        lcg_state_ = lcg_state_ * 1664525U + 1013904223U;
        constexpr uint32_t kSpan = kBlinkMaxMs - kBlinkMinMs + 1U;
        return kBlinkMinMs + ((lcg_state_ >> 16) % kSpan);
    }

    XiaoRuiVoiceState voice_state_ = XiaoRuiVoiceState::kIdle;
    bool muted_ = false;
    uint8_t audio_energy_ = 0;
    uint32_t lcg_state_ = 0x5A17C0DEu;
    bool blink_initialized_ = false;
    uint64_t next_blink_ms_ = 0;
    uint64_t blink_until_ms_ = 0;
    uint64_t blush_until_ms_ = 0;
    uint64_t dizzy_until_ms_ = 0;
    uint64_t dizzy_cooldown_until_ms_ = 0;
    uint64_t wink_until_ms_ = 0;
    uint64_t poke_until_ms_ = 0;
    bool has_shake_hit_ = false;
    uint64_t first_shake_ms_ = 0;
};

// --- Screen 3: 25-Minute Monotonic Pomodoro Controller ----------------------

enum class PomodoroState : uint8_t {
    kIdle = 0,
    kRunning = 1,
    kPaused = 2,
    kCompleted = 3,
};

class PomodoroController {
public:
    static constexpr uint64_t kDefaultDurationMs = 25ULL * 60ULL * 1000ULL;

    explicit PomodoroController(uint64_t duration_ms = kDefaultDurationMs)
        : duration_ms_(duration_ms), remaining_ms_(duration_ms) {}

    void Start(uint64_t now_ms) {
        if (state_ == PomodoroState::kRunning) {
            return;
        }
        if (state_ == PomodoroState::kCompleted) {
            remaining_ms_ = duration_ms_;
        }
        state_ = PomodoroState::kRunning;
        last_tick_ms_ = now_ms;
    }

    void Pause(uint64_t now_ms) {
        if (state_ != PomodoroState::kRunning) {
            return;
        }
        Tick(now_ms);
        if (state_ == PomodoroState::kRunning) {
            state_ = PomodoroState::kPaused;
        }
    }

    void Toggle(uint64_t now_ms) {
        if (state_ == PomodoroState::kRunning) {
            Pause(now_ms);
        } else {
            Start(now_ms);
        }
    }

    void Reset() {
        state_ = PomodoroState::kIdle;
        remaining_ms_ = duration_ms_;
        last_tick_ms_ = 0;
    }

    bool Tick(uint64_t now_ms) {
        if (state_ != PomodoroState::kRunning) {
            return false;
        }
        if (now_ms > last_tick_ms_) {
            const uint64_t elapsed = now_ms - last_tick_ms_;
            last_tick_ms_ = now_ms;
            if (elapsed >= remaining_ms_) {
                remaining_ms_ = 0;
                state_ = PomodoroState::kCompleted;
                return true;
            }
            remaining_ms_ -= elapsed;
        }
        return false;
    }

    PomodoroState state() const { return state_; }
    uint64_t duration_ms() const { return duration_ms_; }
    uint64_t remaining_ms() const { return remaining_ms_; }
    uint64_t remaining_seconds() const { return (remaining_ms_ + 999ULL) / 1000ULL; }
    uint32_t minutes() const { return static_cast<uint32_t>(remaining_seconds() / 60ULL); }
    uint32_t seconds() const { return static_cast<uint32_t>(remaining_seconds() % 60ULL); }
    bool is_running() const { return state_ == PomodoroState::kRunning; }
    bool is_completed() const { return state_ == PomodoroState::kCompleted; }

private:
    uint64_t duration_ms_ = kDefaultDurationMs;
    uint64_t remaining_ms_ = kDefaultDurationMs;
    uint64_t last_tick_ms_ = 0;
    PomodoroState state_ = PomodoroState::kIdle;
};

// --- Screen 5 Mini-Game 1: Flappy XiaoRui (480x286 Arena) -------------------

class FlappyXiaoRuiGame {
public:
    static constexpr int32_t kArenaWidth = 480;
    static constexpr int32_t kArenaHeight = 286;
    static constexpr float kPlayerX = 96.0f;
    static constexpr float kPlayerSize = 44.0f;
    static constexpr float kHitboxSize = 30.0f;
    static constexpr float kGravityPxPerSec2 = 720.0f;
    static constexpr float kFlapVelocityPxPerSec = -250.0f;
    static constexpr float kMaxFallSpeed = 380.0f;
    static constexpr float kPipeWidth = 48.0f;
    static constexpr float kPipeGap = 104.0f;
    static constexpr float kPipeSpeedPxPerSec = 135.0f;
    static constexpr float kPipeSpacing = 190.0f;
    static constexpr size_t kMaxPipes = 3;

    enum class State : uint8_t {
        kReady = 0,
        kPlaying = 1,
        kGameOver = 2,
    };

    struct Pipe {
        float x = 0.0f;
        float gap_center_y = 143.0f;
        bool scored = false;
        bool active = false;
    };

    FlappyXiaoRuiGame() { Reset(); }

    void Reset() {
        ClearPipes();
        state_ = State::kReady;
        score_ = 0;
        player_y_ = (static_cast<float>(kArenaHeight) - kPlayerSize) * 0.5f;
        player_vy_ = 0.0f;
    }

    void ClearPipes() {
        for (auto& p : pipes_) {
            p = Pipe{};
        }
    }

    bool SpawnPipe(float x, float gap_center_y) {
        if (!std::isfinite(x) || !std::isfinite(gap_center_y)) {
            return false;
        }
        const float min_gap_y = kPipeGap * 0.5f + 20.0f;
        const float max_gap_y = static_cast<float>(kArenaHeight) - kPipeGap * 0.5f - 20.0f;
        for (auto& p : pipes_) {
            if (!p.active) {
                p.active = true;
                p.x = x;
                p.gap_center_y = std::clamp(gap_center_y, min_gap_y, max_gap_y);
                p.scored = false;
                return true;
            }
        }
        return false;
    }

    void Flap() {
        if (state_ == State::kGameOver) {
            return;
        }
        if (state_ == State::kReady) {
            bool any_active = false;
            for (const auto& p : pipes_) {
                if (p.active) {
                    any_active = true;
                    break;
                }
            }
            if (!any_active) {
                for (size_t i = 0; i < kMaxPipes; ++i) {
                    const float x =
                        static_cast<float>(kArenaWidth) + 40.0f + static_cast<float>(i) * kPipeSpacing;
                    SpawnPipe(x, NextGapCenterY());
                }
            }
            state_ = State::kPlaying;
        }
        player_vy_ = kFlapVelocityPxPerSec;
    }

    void RestartAndFlap() {
        Reset();
        Flap();
    }

    bool Step(float dt_s) {
        if (state_ != State::kPlaying) {
            return false;
        }
        if (!std::isfinite(dt_s) || dt_s <= 0.0f) {
            return state_ == State::kPlaying;
        }
        const float dt = std::clamp(dt_s, 0.0f, 0.05f);
        player_vy_ = std::min(player_vy_ + kGravityPxPerSec2 * dt, kMaxFallSpeed);
        player_y_ += player_vy_ * dt;

        const float margin = (kPlayerSize - kHitboxSize) * 0.5f;
        const float hb_left = kPlayerX + margin;
        const float hb_right = hb_left + kHitboxSize;
        const float hb_top = player_y_ + margin;
        const float hb_bottom = hb_top + kHitboxSize;

        if (hb_top < 0.0f || hb_bottom > static_cast<float>(kArenaHeight)) {
            state_ = State::kGameOver;
            return false;
        }

        for (auto& p : pipes_) {
            if (!p.active) {
                continue;
            }
            p.x -= kPipeSpeedPxPerSec * dt;

            if (hb_right > p.x && hb_left < (p.x + kPipeWidth)) {
                const float gap_top = p.gap_center_y - kPipeGap * 0.5f;
                const float gap_bottom = p.gap_center_y + kPipeGap * 0.5f;
                if (hb_top < gap_top || hb_bottom > gap_bottom) {
                    state_ = State::kGameOver;
                    return false;
                }
            }

            if (!p.scored && (p.x + kPipeWidth) < kPlayerX) {
                p.scored = true;
                ++score_;
                if (score_ > high_score_) {
                    high_score_ = score_;
                }
            }
        }

        for (auto& p : pipes_) {
            if (p.active && (p.x + kPipeWidth) < 0.0f) {
                float rightmost_x = static_cast<float>(kArenaWidth);
                for (const auto& other : pipes_) {
                    if (other.active && (&other != &p)) {
                        rightmost_x = std::max(rightmost_x, other.x + kPipeSpacing);
                    }
                }
                p.x = rightmost_x;
                p.gap_center_y = NextGapCenterY();
                p.scored = false;
            }
        }

        return true;
    }

    bool StepMs(uint32_t dt_ms) {
        uint32_t rem = dt_ms;
        while (rem > 0 && state_ == State::kPlaying) {
            const uint32_t chunk = std::min<uint32_t>(rem, 20U);
            if (!Step(static_cast<float>(chunk) * 0.001f)) {
                return false;
            }
            rem -= chunk;
        }
        return state_ == State::kPlaying;
    }

    State state() const { return state_; }
    uint32_t score() const { return score_; }
    uint32_t high_score() const { return high_score_; }
    float player_x() const { return kPlayerX; }
    float player_y() const { return player_y_; }
    float player_vy() const { return player_vy_; }
    const std::array<Pipe, kMaxPipes>& pipes() const { return pipes_; }

private:
    float NextGapCenterY() {
        lcg_state_ = lcg_state_ * 1664525U + 1013904223U;
        const float min_y = kPipeGap * 0.5f + 24.0f;
        const float max_y = static_cast<float>(kArenaHeight) - kPipeGap * 0.5f - 24.0f;
        const float unit = static_cast<float>((lcg_state_ >> 16) & 0xFFFFU) / 65535.0f;
        return min_y + unit * (max_y - min_y);
    }

    State state_ = State::kReady;
    uint32_t score_ = 0;
    uint32_t high_score_ = 0;
    float player_y_ = 0.0f;
    float player_vy_ = 0.0f;
    uint32_t lcg_state_ = 0x13572468u;
    std::array<Pipe, kMaxPipes> pipes_{};
};

// --- Screen 5 Mini-Game 2: ICM-42607 Tilt-to-Collect Star (480x286) ---------

class TiltStarGame {
public:
    static constexpr int32_t kArenaWidth = 480;
    static constexpr int32_t kArenaHeight = 286;
    static constexpr float kPlayerSize = 44.0f;
    static constexpr float kStarRadius = 14.0f;
    static constexpr int16_t kDeadzoneMg = 80;
    static constexpr float kDamping = 0.90f;
    static constexpr float kAccelScale = 0.012f;
    static constexpr float kMaxSpeedPxPerStep = 14.0f;

    TiltStarGame() { Reset(); }

    void SetActive(bool active) { active_ = active; }
    bool is_active() const { return active_; }
    bool ShouldLockAutoRotation() const { return active_; }

    void Reset() {
        player_x_ = (static_cast<float>(kArenaWidth) - kPlayerSize) * 0.5f;
        player_y_ = (static_cast<float>(kArenaHeight) - kPlayerSize) * 0.5f;
        vx_ = 0.0f;
        vy_ = 0.0f;
        score_ = 0;
        ClearCalibration();
        SpawnStar(96.0f, 80.0f);
    }

    // Captures the current resting gravity orientation (upright 180 deg, upright 0 deg,
    // or flat on desk) as neutral (0, 0) so tilting in any posture controls the sprite.
    // On CHD-ESP32-S3-BOX ICM-42607 mounting, screen-horizontal (long axis) X is opposite
    // to raw +ax at 0 deg (so +ax at 180 deg moves sprite right).
    void CalibrateNeutral(int16_t ax_mg, int16_t ay_mg, bool rotated_180) {
        base_x_mg_ = rotated_180 ? static_cast<int32_t>(ax_mg) : -static_cast<int32_t>(ax_mg);
        base_y_mg_ = rotated_180 ? -static_cast<int32_t>(ay_mg) : static_cast<int32_t>(ay_mg);
        has_baseline_ = true;
    }

    void ClearCalibration() {
        base_x_mg_ = 0;
        base_y_mg_ = 0;
        has_baseline_ = false;
    }

    bool is_calibrated() const { return has_baseline_; }

    void SpawnStar(float center_x, float center_y) {
        if (!std::isfinite(center_x) || !std::isfinite(center_y)) {
            return;
        }
        star_x_ = std::clamp(center_x, kStarRadius, static_cast<float>(kArenaWidth) - kStarRadius);
        star_y_ = std::clamp(center_y, kStarRadius, static_cast<float>(kArenaHeight) - kStarRadius);
    }

    static int32_t ApplyDeadzoneMg(int32_t raw_mg) {
        if (raw_mg >= -static_cast<int32_t>(kDeadzoneMg) &&
            raw_mg <= static_cast<int32_t>(kDeadzoneMg)) {
            return 0;
        }
        return raw_mg > 0 ? (raw_mg - static_cast<int32_t>(kDeadzoneMg))
                          : (raw_mg + static_cast<int32_t>(kDeadzoneMg));
    }

    bool StepImu(int16_t ax_mg, int16_t ay_mg, bool rotated_180) {
        const int32_t eff_x =
            (rotated_180 ? static_cast<int32_t>(ax_mg) : -static_cast<int32_t>(ax_mg)) -
            base_x_mg_;
        const int32_t eff_y =
            (rotated_180 ? -static_cast<int32_t>(ay_mg) : static_cast<int32_t>(ay_mg)) -
            base_y_mg_;
        const int32_t dx_mg = ApplyDeadzoneMg(eff_x);
        const int32_t dy_mg = ApplyDeadzoneMg(eff_y);

        vx_ = std::clamp((vx_ + static_cast<float>(dx_mg) * kAccelScale) * kDamping,
                         -kMaxSpeedPxPerStep, kMaxSpeedPxPerStep);
        vy_ = std::clamp((vy_ + static_cast<float>(dy_mg) * kAccelScale) * kDamping,
                         -kMaxSpeedPxPerStep, kMaxSpeedPxPerStep);

        player_x_ += vx_;
        player_y_ += vy_;

        const float max_x = static_cast<float>(kArenaWidth) - kPlayerSize;
        const float max_y = static_cast<float>(kArenaHeight) - kPlayerSize;
        if (player_x_ < 0.0f) {
            player_x_ = 0.0f;
            vx_ = 0.0f;
        } else if (player_x_ > max_x) {
            player_x_ = max_x;
            vx_ = 0.0f;
        }
        if (player_y_ < 0.0f) {
            player_y_ = 0.0f;
            vy_ = 0.0f;
        } else if (player_y_ > max_y) {
            player_y_ = max_y;
            vy_ = 0.0f;
        }

        const float px_center = player_x_ + kPlayerSize * 0.5f;
        const float py_center = player_y_ + kPlayerSize * 0.5f;
        const float ddx = px_center - star_x_;
        const float ddy = py_center - star_y_;
        const float hit_r = kPlayerSize * 0.5f + kStarRadius;
        if ((ddx * ddx + ddy * ddy) <= (hit_r * hit_r)) {
            ++score_;
            if (score_ > high_score_) {
                high_score_ = score_;
            }
            RespawnStarAwayFromPlayer();
            return true;
        }
        return false;
    }

    uint32_t score() const { return score_; }
    uint32_t high_score() const { return high_score_; }
    float player_x() const { return player_x_; }
    float player_y() const { return player_y_; }
    float vx() const { return vx_; }
    float vy() const { return vy_; }
    float star_x() const { return star_x_; }
    float star_y() const { return star_y_; }

private:
    void RespawnStarAwayFromPlayer() {
        const float px_center = player_x_ + kPlayerSize * 0.5f;
        const float py_center = player_y_ + kPlayerSize * 0.5f;
        const float min_x = kStarRadius + 16.0f;
        const float max_x = static_cast<float>(kArenaWidth) - kStarRadius - 16.0f;
        const float min_y = kStarRadius + 16.0f;
        const float max_y = static_cast<float>(kArenaHeight) - kStarRadius - 16.0f;

        for (int attempt = 0; attempt < 8; ++attempt) {
            lcg_state_ = lcg_state_ * 1664525U + 1013904223U;
            const float ux = static_cast<float>((lcg_state_ >> 16) & 0xFFFFU) / 65535.0f;
            lcg_state_ = lcg_state_ * 1664525U + 1013904223U;
            const float uy = static_cast<float>((lcg_state_ >> 16) & 0xFFFFU) / 65535.0f;
            const float cand_x = min_x + ux * (max_x - min_x);
            const float cand_y = min_y + uy * (max_y - min_y);
            const float dx = cand_x - px_center;
            const float dy = cand_y - py_center;
            if ((dx * dx + dy * dy) >= (72.0f * 72.0f)) {
                star_x_ = cand_x;
                star_y_ = cand_y;
                return;
            }
        }
        star_x_ = (px_center < static_cast<float>(kArenaWidth) * 0.5f) ? max_x : min_x;
        star_y_ = (py_center < static_cast<float>(kArenaHeight) * 0.5f) ? max_y : min_y;
    }

    bool active_ = false;
    bool has_baseline_ = false;
    int32_t base_x_mg_ = 0;
    int32_t base_y_mg_ = 0;
    uint32_t score_ = 0;
    uint32_t high_score_ = 0;
    float player_x_ = 0.0f;
    float player_y_ = 0.0f;
    float vx_ = 0.0f;
    float vy_ = 0.0f;
    float star_x_ = 96.0f;
    float star_y_ = 80.0f;
    uint32_t lcg_state_ = 0x2468ACE0u;
};

// --- Backlight PWM Brightness & 60s Battery-Discharge Auto-Dim Policy -------

class BacklightPowerPolicy {
public:
    static constexpr std::array<uint8_t, 3> kBrightnessLevels = {25U, 60U, 95U};
    static constexpr uint8_t kDefaultBrightnessPct = 60U;
    static constexpr uint8_t kDimmedBrightnessPct = 15U;
    static constexpr uint64_t kIdleDimTimeoutMs = 60000ULL;

    static uint8_t SanitizeNvsBrightness(int32_t raw_pct) {
        if (raw_pct <= 0 || raw_pct > 100) {
            return kDefaultBrightnessPct;
        }
        if (raw_pct <= 42) {
            return kBrightnessLevels[0];
        }
        if (raw_pct <= 77) {
            return kBrightnessLevels[1];
        }
        return kBrightnessLevels[2];
    }

    explicit BacklightPowerPolicy(int32_t initial_nvs_pct = kDefaultBrightnessPct,
                                  uint64_t now_ms = 0)
        : user_brightness_pct_(SanitizeNvsBrightness(initial_nvs_pct)),
          last_activity_ms_(now_ms) {}

    void RestoreFromNvs(int32_t raw_pct, uint64_t now_ms = 0) {
        user_brightness_pct_ = SanitizeNvsBrightness(raw_pct);
        dimmed_ = false;
        last_activity_ms_ = now_ms;
    }

    uint8_t CycleBrightness(uint64_t now_ms) {
        if (user_brightness_pct_ == kBrightnessLevels[0]) {
            user_brightness_pct_ = kBrightnessLevels[1];
        } else if (user_brightness_pct_ == kBrightnessLevels[1]) {
            user_brightness_pct_ = kBrightnessLevels[2];
        } else {
            user_brightness_pct_ = kBrightnessLevels[0];
        }
        dimmed_ = false;
        last_activity_ms_ = now_ms;
        return user_brightness_pct_;
    }

    bool SetUserBrightness(int32_t pct, uint64_t now_ms) {
        const uint8_t prev = effective_brightness_pct();
        user_brightness_pct_ = SanitizeNvsBrightness(pct);
        dimmed_ = false;
        last_activity_ms_ = now_ms;
        return effective_brightness_pct() != prev;
    }

    bool OnUserActivity(uint64_t now_ms) {
        last_activity_ms_ = now_ms;
        if (dimmed_) {
            dimmed_ = false;
            return true;
        }
        return false;
    }

    bool OnTouch(uint64_t now_ms) { return OnUserActivity(now_ms); }
    bool OnWake(uint64_t now_ms) { return OnUserActivity(now_ms); }
    bool OnShake(uint64_t now_ms) { return OnUserActivity(now_ms); }

    bool Tick(bool has_battery, bool charging, uint64_t now_ms) {
        const bool on_battery_discharge = has_battery && !charging;
        if (!on_battery_discharge) {
            last_activity_ms_ = now_ms;
            if (dimmed_) {
                dimmed_ = false;
                return true;
            }
            return false;
        }
        if (!dimmed_ && now_ms >= last_activity_ms_ &&
            (now_ms - last_activity_ms_) >= kIdleDimTimeoutMs) {
            dimmed_ = true;
            return true;
        }
        return false;
    }

    uint8_t user_brightness_pct() const { return user_brightness_pct_; }
    uint8_t effective_brightness_pct() const {
        return dimmed_ ? kDimmedBrightnessPct : user_brightness_pct_;
    }
    bool is_dimmed() const { return dimmed_; }

private:
    uint8_t user_brightness_pct_ = kDefaultBrightnessPct;
    bool dimmed_ = false;
    uint64_t last_activity_ms_ = 0;
};

}  // namespace hm

#endif  // HM_UI_FIVE_SCREEN_STATE_H_
