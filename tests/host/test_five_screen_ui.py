#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Host C++17 (-fno-exceptions -fno-rtti) unit tests for five_screen_state.h."""

from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent.parent

HARNESS_CPP = r"""
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>

#include "ui/five_screen_state.h"

int main() {
    // 1. FiveScreenNav: default page, NVS bounds/restore, swipe classification, 280ms debounce, wrap/clamp
    {
        hm::FiveScreenNav nav;
        assert(nav.page() == hm::FiveScreenPage::kAnimeTheater);
        assert(nav.page_index() == 0);
        assert(std::string(hm::FiveScreenPageName(nav.page())) == "anime_theater");

        // NVS sanitize & restore
        assert(hm::SanitizeFiveScreenPage(0) == hm::FiveScreenPage::kAnimeTheater);
        assert(hm::SanitizeFiveScreenPage(4) == hm::FiveScreenPage::kArcadeLab);
        assert(hm::SanitizeFiveScreenPage(-1) == hm::FiveScreenPage::kAnimeTheater);
        assert(hm::SanitizeFiveScreenPage(5) == hm::FiveScreenPage::kAnimeTheater);
        assert(hm::SanitizeFiveScreenPage(255) == hm::FiveScreenPage::kAnimeTheater);

        nav.RestoreFromNvs(3);
        assert(nav.page() == hm::FiveScreenPage::kCyberDeck);
        assert(std::string(hm::FiveScreenPageName(nav.page())) == "cyber_deck");
        nav.RestoreFromNvs(255);
        assert(nav.page() == hm::FiveScreenPage::kAnimeTheater);

        // Swipe threshold: |dx| >= 36 && |dx| * 4 > |dy| * 5 (|dx| > 1.25 * |dy|)
        assert(hm::FiveScreenNav::ClassifySwipe(-35, 0) == hm::FiveScreenNav::SwipeDir::kNone);
        assert(hm::FiveScreenNav::ClassifySwipe(35, 0) == hm::FiveScreenNav::SwipeDir::kNone);
        assert(hm::FiveScreenNav::ClassifySwipe(-36, 0) == hm::FiveScreenNav::SwipeDir::kNext);
        assert(hm::FiveScreenNav::ClassifySwipe(36, 0) == hm::FiveScreenNav::SwipeDir::kPrev);
        // |dx| == |dy| * 1.25 (50 * 4 == 40 * 5 = 200) must be rejected (not strictly >)
        assert(hm::FiveScreenNav::ClassifySwipe(-50, 40) == hm::FiveScreenNav::SwipeDir::kNone);
        assert(hm::FiveScreenNav::ClassifySwipe(-51, 40) == hm::FiveScreenNav::SwipeDir::kNext);
        // Natural diagonal thumb swipe (-60, 40) now passes (240 > 200)
        assert(hm::FiveScreenNav::ClassifySwipe(-60, 40) == hm::FiveScreenNav::SwipeDir::kNext);
        // 36 * 4 = 144 > 28 * 5 = 140; 36 * 4 = 144 <= 29 * 5 = 145
        assert(hm::FiveScreenNav::ClassifySwipe(36, 28) == hm::FiveScreenNav::SwipeDir::kPrev);
        assert(hm::FiveScreenNav::ClassifySwipe(36, 29) == hm::FiveScreenNav::SwipeDir::kNone);

        // First swipe at now_ms == 0 must succeed (has_switched_ flag check)
        assert(nav.HandleSwipe(-60, 0, 0));
        assert(nav.page() == hm::FiveScreenPage::kAnimePop);

        // 180 ms debounce
        assert(!nav.HandleSwipe(-60, 0, 179));
        assert(nav.page() == hm::FiveScreenPage::kAnimePop);
        assert(nav.HandleSwipe(-60, 0, 180));
        assert(nav.page() == hm::FiveScreenPage::kPaperClock);

        // Wrap-around 4 -> 0 and 0 -> 4
        assert(nav.SetPage(hm::FiveScreenPage::kArcadeLab, 600));
        assert(nav.HandleSwipe(-70, 0, 900));
        assert(nav.page() == hm::FiveScreenPage::kAnimeTheater);
        assert(nav.HandleSwipe(70, 0, 1200));
        assert(nav.page() == hm::FiveScreenPage::kArcadeLab);

        // Non-wrapping clamp mode
        hm::FiveScreenNav clamped(0, false);
        assert(!clamped.HandleSwipe(80, 0, 0));
        assert(clamped.page() == hm::FiveScreenPage::kAnimeTheater);
        assert(clamped.SetPage(hm::FiveScreenPage::kArcadeLab, 300, true));
        assert(!clamped.HandleSwipe(-80, 0, 600));
        assert(clamped.page() == hm::FiveScreenPage::kArcadeLab);
    }

    // 2. XiaoRuiPersonaController: 8 states, blink cycle, mouth sync, blush, dizzy + cooldown, wink
    {
        hm::XiaoRuiPersonaController p(0x12345678u);

        // 8 canonical voice states + unknown fallback
        struct StateExpect {
            const char* name;
            hm::XiaoRuiVoiceState state;
            hm::XiaoRuiPose pose;
        };
        const StateExpect cases[] = {
            {"idle", hm::XiaoRuiVoiceState::kIdle, hm::XiaoRuiPose::kIdle},
            {"listening", hm::XiaoRuiVoiceState::kListening, hm::XiaoRuiPose::kIdle},
            {"wake", hm::XiaoRuiVoiceState::kWake, hm::XiaoRuiPose::kIdle},
            {"thinking", hm::XiaoRuiVoiceState::kThinking, hm::XiaoRuiPose::kMusicThink},
            {"speaking", hm::XiaoRuiVoiceState::kSpeaking, hm::XiaoRuiPose::kSpeak},
            {"music", hm::XiaoRuiVoiceState::kMusic, hm::XiaoRuiPose::kMusicThink},
            {"muted", hm::XiaoRuiVoiceState::kMuted, hm::XiaoRuiPose::kSleep},
            {"error", hm::XiaoRuiVoiceState::kError, hm::XiaoRuiPose::kIdle},
        };
        for (const auto& c : cases) {
            assert(hm::ParseXiaoRuiVoiceState(c.name) == c.state);
            assert(std::string(hm::XiaoRuiVoiceStateToString(c.state)) == c.name);
            p.SetAssistantState(c.name);
            assert(p.effective_voice_state() == c.state);
            assert(p.current_pose(0) == c.pose);
        }
        assert(hm::ParseXiaoRuiVoiceState("unexpected_state") == hm::XiaoRuiVoiceState::kIdle);

        // Listening shows kListen diff when not blinking/transient
        p.SetAssistantState("listening");
        assert(p.current_diff(100) == hm::XiaoRuiDiffExpression::kListen);

        // Speaking 3-frame audio energy mouth sync (<18 -> kNone, 18..54 -> kMouthMid, >=55 -> kMouthWide)
        p.SetAssistantState("speaking");
        p.SetAudioEnergy(0);
        assert(p.current_diff(100) == hm::XiaoRuiDiffExpression::kNone);
        p.SetAudioEnergy(17);
        assert(p.current_diff(100) == hm::XiaoRuiDiffExpression::kNone);
        p.SetAudioEnergy(18);
        assert(p.current_diff(100) == hm::XiaoRuiDiffExpression::kMouthMid);
        p.SetAudioEnergy(54);
        assert(p.current_diff(100) == hm::XiaoRuiDiffExpression::kMouthMid);
        p.SetAudioEnergy(55);
        assert(p.current_diff(100) == hm::XiaoRuiDiffExpression::kMouthWide);
        p.SetAudioEnergy(150);  // clamped to 100
        assert(p.audio_energy() == 100);
        assert(p.current_diff(100) == hm::XiaoRuiDiffExpression::kMouthWide);

        // Muted flag overrides to kSleep & suppresses diffs
        p.SetMuted(true);
        assert(p.current_pose(100) == hm::XiaoRuiPose::kSleep);
        assert(p.current_diff(100) == hm::XiaoRuiDiffExpression::kNone);
        p.SetMuted(false);

        // Deterministic blink cycle (3200-5200 ms interval, ~150 ms duration) over 20 cycles
        p.SetAssistantState("idle");
        p.Tick(0);
        uint64_t prev_blink_start = 0;
        bool prev_blinking = false;
        int blink_count = 0;
        uint64_t t = 0;
        while (blink_count < 20 && t < 150000ULL) {
            t += 10ULL;
            p.Tick(t);
            const bool blinking = p.is_blinking(t);
            if (blinking && !prev_blinking) {
                const uint64_t interval = t - prev_blink_start;
                assert(interval >= hm::XiaoRuiPersonaController::kBlinkMinMs);
                assert(interval <= hm::XiaoRuiPersonaController::kBlinkMaxMs + 10ULL);
                assert(p.current_diff(t) == hm::XiaoRuiDiffExpression::kBlink);
                // Check ~150ms duration
                assert(p.is_blinking(t + 140ULL));
                assert(!p.is_blinking(t + 160ULL));
                prev_blink_start = t;
                ++blink_count;
            }
            prev_blinking = blinking;
        }
        assert(blink_count == 20);

        // Head-pat blush (2000 ms) & Body-poke wink (1800 ms)
        const uint64_t pat_t = 200000ULL;
        p.TriggerHeadPat(pat_t);
        assert(p.is_blushing(pat_t));
        assert(p.current_diff(pat_t + 1999ULL) == hm::XiaoRuiDiffExpression::kBlush);
        assert(!p.is_blushing(pat_t + 2000ULL));

        const uint64_t poke_t = 210000ULL;
        p.TriggerBodyPoke(poke_t);
        assert(p.is_poked(poke_t));
        assert(p.is_winking(poke_t));
        assert(p.current_diff(poke_t + 1199ULL) == hm::XiaoRuiDiffExpression::kWink);
        assert(!p.is_poked(poke_t + 1800ULL));

        // IMU shake dizzy: |mag - 1000| > 850 x2 within 1200 ms -> 2500 ms dizzy + 3000 ms cooldown
        const uint64_t s_t = 300000ULL;
        // Exact boundary |1850 - 1000| == 850 (not strictly >) must NOT trigger
        assert(!p.OnImuAccel(1850, 0, 0, s_t));
        // Single spike |1900 - 1000| == 900 > 850 arms, does not trigger yet
        assert(!p.OnImuAccel(1900, 0, 0, s_t + 100ULL));
        assert(!p.is_dizzy(s_t + 100ULL));
        // Expired window (> 1200 ms) resets arming
        assert(!p.OnImuAccel(1900, 0, 0, s_t + 1400ULL));
        assert(!p.is_dizzy(s_t + 1400ULL));
        // 2nd spike within 1200 ms triggers dizzy for 2500 ms (also verify Z axis contributes!)
        assert(p.OnImuAccel(0, 0, 1900, s_t + 1800ULL));
        const uint64_t dizzy_start = s_t + 1800ULL;
        assert(p.is_dizzy(dizzy_start));
        assert(p.current_diff(dizzy_start + 2499ULL) == hm::XiaoRuiDiffExpression::kDizzy);
        assert(!p.is_dizzy(dizzy_start + 2500ULL));

        // Cooldown of 3000 ms after dizzy expires blocks new shake triggers
        assert(p.is_in_dizzy_cooldown(dizzy_start + 2500ULL));
        assert(!p.OnImuAccel(2000, 0, 0, dizzy_start + 3000ULL));
        assert(!p.OnImuAccel(2000, 0, 0, dizzy_start + 3500ULL));
        assert(!p.is_dizzy(dizzy_start + 3500ULL));
        // After cooldown (2500 + 3000 = 5500 ms), freefall spike (~100 mg -> |100-1000|=900 > 850) x2 works
        assert(!p.OnImuAccel(100, 0, 0, dizzy_start + 5500ULL));
        assert(p.OnImuAccel(0, 100, 0, dizzy_start + 5800ULL));
        assert(p.is_dizzy(dizzy_start + 5800ULL));

        // Capture wink overrides dizzy/blush and keeps upright kIdle pose even when muted
        p.SetMuted(true);
        p.TriggerCaptureWink(dizzy_start + 5900ULL, 1200U);
        assert(p.is_winking(dizzy_start + 5900ULL));
        assert(p.current_diff(dizzy_start + 5900ULL) == hm::XiaoRuiDiffExpression::kWink);
        assert(p.current_pose(dizzy_start + 5900ULL) == hm::XiaoRuiPose::kIdle);
        // After wink & dizzy expire, muted state cleanly returns to kSleep
        assert(!p.is_winking(dizzy_start + 7100ULL));
        assert(p.current_pose(dizzy_start + 9000ULL) == hm::XiaoRuiPose::kSleep);
        assert(p.current_diff(dizzy_start + 9000ULL) == hm::XiaoRuiDiffExpression::kNone);
    }

    // 3. PomodoroController: 25-min monotonic timer
    {
        hm::PomodoroController pomo;
        assert(pomo.state() == hm::PomodoroState::kIdle);
        assert(pomo.remaining_ms() == 1500000ULL);
        assert(pomo.minutes() == 25 && pomo.seconds() == 0);

        pomo.Start(1000ULL);
        assert(pomo.is_running());
        assert(!pomo.Tick(61000ULL));
        assert(pomo.minutes() == 24 && pomo.seconds() == 0);

        // Monotonic guard: backwards timestamp does not underflow or decrement
        assert(!pomo.Tick(50000ULL));
        assert(pomo.remaining_ms() == 1440000ULL);

        // Pause holds remaining_ms
        pomo.Pause(121000ULL);
        assert(pomo.state() == hm::PomodoroState::kPaused);
        assert(pomo.minutes() == 23 && pomo.seconds() == 0);
        assert(!pomo.Tick(241000ULL));
        assert(pomo.remaining_ms() == 1380000ULL);

        // Resume to completion -> Tick returns true ONLY on transition edge
        pomo.Toggle(300000ULL);
        assert(pomo.is_running());
        assert(pomo.Tick(300000ULL + 1380000ULL));
        assert(pomo.is_completed());
        assert(pomo.remaining_ms() == 0);
        assert(pomo.minutes() == 0 && pomo.seconds() == 0);
        assert(!pomo.Tick(300000ULL + 1390000ULL));

        pomo.Reset();
        assert(pomo.state() == hm::PomodoroState::kIdle);
        assert(pomo.remaining_ms() == 1500000ULL);
    }

    // 4. FlappyXiaoRuiGame: 480x286 arena, pipe pass/score/high-score, collisions, Reset
    {
        hm::FlappyXiaoRuiGame flappy;
        assert(flappy.state() == hm::FlappyXiaoRuiGame::State::kReady);
        assert(flappy.score() == 0 && flappy.high_score() == 0);

        // Clear a pipe cleanly for scoring
        flappy.ClearPipes();
        assert(flappy.SpawnPipe(220.0f, 143.0f));
        flappy.Flap();
        assert(flappy.state() == hm::FlappyXiaoRuiGame::State::kPlaying);
        // Step with periodic flaps when descending below gap center so we pass x=220 cleanly
        for (int i = 0; i < 65; ++i) {
            if (flappy.player_y() > 130.0f) {
                flappy.Flap();
            }
            assert(flappy.StepMs(20));
        }
        assert(flappy.score() == 1);
        assert(flappy.high_score() == 1);

        // Reset preserves high_score_
        flappy.Reset();
        assert(flappy.state() == hm::FlappyXiaoRuiGame::State::kReady);
        assert(flappy.score() == 0);
        assert(flappy.high_score() == 1);

        // Pipe collision triggers kGameOver
        flappy.ClearPipes();
        assert(flappy.SpawnPipe(98.0f, 220.0f));  // gap far below center player -> top pipe hits
        flappy.Flap();
        assert(!flappy.StepMs(40));
        assert(flappy.state() == hm::FlappyXiaoRuiGame::State::kGameOver);

        // Floor collision triggers kGameOver
        flappy.Reset();
        flappy.ClearPipes();
        flappy.Flap();
        bool alive = true;
        for (int i = 0; i < 100 && alive; ++i) {
            alive = flappy.StepMs(20);
        }
        assert(!alive);
        assert(flappy.state() == hm::FlappyXiaoRuiGame::State::kGameOver);

        // Regression: NaN/non-finite inputs in Step() and SpawnPipe() must not poison state
        flappy.Reset();
        const float qnan = std::numeric_limits<float>::quiet_NaN();
        assert(!flappy.SpawnPipe(qnan, qnan));
        assert(!flappy.SpawnPipe(220.0f, qnan));
        for (const auto& pipe : flappy.pipes()) {
            assert(!pipe.active);
            assert(std::isfinite(pipe.x));
            assert(std::isfinite(pipe.gap_center_y));
        }
        assert(flappy.SpawnPipe(300.0f, 143.0f));
        flappy.Flap();
        const float y_before = flappy.player_y();
        const float vy_before = flappy.player_vy();
        const float pipe0_x_before = flappy.pipes()[0].x;
        assert(flappy.Step(qnan));
        assert(flappy.state() == hm::FlappyXiaoRuiGame::State::kPlaying);
        assert(std::isfinite(flappy.player_y()) && flappy.player_y() == y_before);
        assert(std::isfinite(flappy.player_vy()) && flappy.player_vy() == vy_before);
        assert(std::isfinite(flappy.pipes()[0].x) && flappy.pipes()[0].x == pipe0_x_before);
        assert(flappy.Step(-0.02f));
        assert(flappy.player_y() == y_before && flappy.player_vy() == vy_before);
        assert(flappy.Step(std::numeric_limits<float>::infinity()));
        assert(std::isfinite(flappy.player_y()) && flappy.player_y() == y_before);
    }

    // 5. TiltStarGame: rotated_180, 80mg deadzone, 0.90 damping, wall clamp, star score, rotation lock
    {
        hm::TiltStarGame tilt;
        assert(!tilt.ShouldLockAutoRotation());
        tilt.SetActive(true);
        assert(tilt.ShouldLockAutoRotation());

        // 80 mg deadzone
        assert(hm::TiltStarGame::ApplyDeadzoneMg(0) == 0);
        assert(hm::TiltStarGame::ApplyDeadzoneMg(80) == 0);
        assert(hm::TiltStarGame::ApplyDeadzoneMg(-80) == 0);
        assert(hm::TiltStarGame::ApplyDeadzoneMg(81) == 1);
        assert(hm::TiltStarGame::ApplyDeadzoneMg(-81) == -1);

        // Deadzone holds velocity at zero
        tilt.SpawnStar(400.0f, 240.0f);
        assert(!tilt.StepImu(80, -80, false));
        assert(tilt.vx() == 0.0f && tilt.vy() == 0.0f);

        // Acceleration + exact 0.90 damping when returning to deadzone (CHD long axis: -ax at 0 deg)
        const float start_x = tilt.player_x();
        tilt.StepImu(-300, 0, false);
        const float vx_after_accel = tilt.vx();
        assert(vx_after_accel > 0.0f);
        assert(tilt.player_x() > start_x);
        tilt.StepImu(0, 0, false);
        assert(std::fabs(tilt.vx() - vx_after_accel * 0.90f) < 1e-4f);

        // rotated_180 flips both axes (+ax moves right, +ay moves up)
        tilt.Reset();
        tilt.SpawnStar(440.0f, 240.0f);
        const float cx = tilt.player_x();
        const float cy = tilt.player_y();
        tilt.StepImu(300, 250, true);
        assert(tilt.player_x() > cx);
        assert(tilt.player_y() < cy);
        assert(tilt.vx() > 0.0f && tilt.vy() < 0.0f);

        // Wall clamping to [0, 480-44] x [0, 286-44]
        for (int i = 0; i < 80; ++i) {
            tilt.StepImu(1000, -1000, false);
        }
        assert(tilt.player_x() == 0.0f && tilt.player_y() == 0.0f);
        assert(tilt.vx() == 0.0f && tilt.vy() == 0.0f);

        // Star collection increments score & high_score
        tilt.Reset();
        tilt.SpawnStar(tilt.player_x() + 22.0f, tilt.player_y() + 22.0f);
        assert(tilt.StepImu(0, 0, false));
        assert(tilt.score() == 1 && tilt.high_score() == 1);

        // Regression: SpawnStar(NaN, NaN) remains finite and within bounds
        tilt.Reset();
        const float qnan = std::numeric_limits<float>::quiet_NaN();
        tilt.SpawnStar(qnan, qnan);
        assert(std::isfinite(tilt.star_x()) && std::isfinite(tilt.star_y()));
        assert(tilt.star_x() >= hm::TiltStarGame::kStarRadius &&
               tilt.star_x() <= static_cast<float>(hm::TiltStarGame::kArenaWidth) - hm::TiltStarGame::kStarRadius);
        assert(tilt.star_y() >= hm::TiltStarGame::kStarRadius &&
               tilt.star_y() <= static_cast<float>(hm::TiltStarGame::kArenaHeight) - hm::TiltStarGame::kStarRadius);

        // Regression: INT16_MIN with rotated_180=true is symmetric to rotated_180=false (no signed overflow)
        tilt.Reset();
        tilt.SpawnStar(440.0f, 240.0f);
        tilt.StepImu(INT16_MIN, INT16_MIN, true);
        assert(tilt.vx() < 0.0f && tilt.vy() > 0.0f);
        const float rot_vx = tilt.vx();
        const float rot_vy = tilt.vy();

        tilt.Reset();
        tilt.SpawnStar(440.0f, 240.0f);
        tilt.StepImu(INT16_MIN, INT16_MIN, false);
        assert(tilt.vx() > 0.0f && tilt.vy() < 0.0f);
        assert(std::fabs(rot_vx + tilt.vx()) < 1e-4f);
        assert(std::fabs(rot_vy + tilt.vy()) < 1e-4f);

        // Upright 180-deg stand calibration: resting ay=-1000mg stays centered (zero drift),
        // and tilting +/-300mg around neutral moves the player smoothly in both directions.
        tilt.Reset();
        tilt.SpawnStar(440.0f, 240.0f);
        tilt.CalibrateNeutral(0, -1000, true);
        assert(tilt.is_calibrated());
        const float cal_x = tilt.player_x();
        const float cal_y = tilt.player_y();
        tilt.StepImu(10, -980, true);  // within 80 mg deadzone of upright neutral
        assert(tilt.vx() == 0.0f && tilt.vy() == 0.0f);
        assert(tilt.player_x() == cal_x && tilt.player_y() == cal_y);
        tilt.StepImu(300, -700, true);  // relative eff_x=+300 (right), eff_y=-300 (up)
        assert(tilt.vx() > 0.0f && tilt.vy() < 0.0f);
        assert(tilt.player_x() > cal_x && tilt.player_y() < cal_y);
    }

    // 6. BacklightPowerPolicy: levels {25,60,95}, NVS sanitize, 60s discharge dim, restore
    {
        hm::BacklightPowerPolicy bl;
        assert(bl.user_brightness_pct() == 60);
        assert(bl.effective_brightness_pct() == 60);
        assert(!bl.is_dimmed());

        // Cycle 60 -> 95 -> 25 -> 60
        assert(bl.CycleBrightness(100) == 95);
        assert(bl.CycleBrightness(200) == 25);
        assert(bl.CycleBrightness(300) == 60);

        // NVS sanitize (invalid -> 60, legacy 85 -> 95, nearest snap)
        assert(hm::BacklightPowerPolicy::SanitizeNvsBrightness(0) == 60);
        assert(hm::BacklightPowerPolicy::SanitizeNvsBrightness(-5) == 60);
        assert(hm::BacklightPowerPolicy::SanitizeNvsBrightness(255) == 60);
        assert(hm::BacklightPowerPolicy::SanitizeNvsBrightness(85) == 95);
        assert(hm::BacklightPowerPolicy::SanitizeNvsBrightness(25) == 25);
        assert(hm::BacklightPowerPolicy::SanitizeNvsBrightness(60) == 60);
        assert(hm::BacklightPowerPolicy::SanitizeNvsBrightness(95) == 95);

        // Never auto-dims while USB-powered (!has_battery) or charging
        bl.RestoreFromNvs(95, 0);
        assert(!bl.Tick(false, false, 120000ULL));
        assert(!bl.is_dimmed() && bl.effective_brightness_pct() == 95);
        assert(!bl.Tick(true, true, 240000ULL));
        assert(!bl.is_dimmed() && bl.effective_brightness_pct() == 95);

        // Battery discharge: 59,999 ms still user brightness; 60,000 ms dims to 15%
        bl.RestoreFromNvs(60, 1000ULL);
        assert(!bl.Tick(true, false, 60999ULL));
        assert(!bl.is_dimmed() && bl.effective_brightness_pct() == 60);
        assert(bl.Tick(true, false, 61000ULL));
        assert(bl.is_dimmed() && bl.effective_brightness_pct() == 15);

        // Immediate restore on OnTouch, OnWake, OnShake, or charging=true
        assert(bl.OnTouch(62000ULL));
        assert(!bl.is_dimmed() && bl.effective_brightness_pct() == 60);

        assert(bl.Tick(true, false, 122000ULL));
        assert(bl.is_dimmed());
        assert(bl.OnWake(123000ULL));
        assert(!bl.is_dimmed() && bl.effective_brightness_pct() == 60);

        assert(bl.Tick(true, false, 183000ULL));
        assert(bl.is_dimmed());
        assert(bl.OnShake(184000ULL));
        assert(!bl.is_dimmed() && bl.effective_brightness_pct() == 60);

        assert(bl.Tick(true, false, 244000ULL));
        assert(bl.is_dimmed());
        assert(bl.Tick(true, true, 245000ULL));
        assert(!bl.is_dimmed() && bl.effective_brightness_pct() == 60);
    }

    std::cout << "test_five_screen_ui: ALL PASSED\n";
    return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        src = tmp / "harness.cc"
        exe = tmp / "test_five_screen_ui"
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
