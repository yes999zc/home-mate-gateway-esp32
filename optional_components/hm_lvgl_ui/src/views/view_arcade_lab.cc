// SPDX-License-Identifier: AGPL-3.0-only
// Screen 5: Dual Mini-Games (Flappy XiaoRui & ICM-42607 Tilt-to-Collect Star) +
// Collapsible Geek Diagnostics Drawer (RSSI / SRAM / PSRAM / TX-RX / BAT / Camera + cam_flip + UiLog).

#include "phase_b_view.h"
#include "ui/ui_log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace hm {

namespace {

constexpr uint32_t kTopBarBg = 0x111827;
constexpr uint32_t kArenaBg = 0x0F172A;
constexpr uint32_t kPipeGreen = 0x22C55E;
constexpr uint32_t kPipeBorder = 0x15803D;
constexpr uint32_t kStarGold = 0xFACC15;
constexpr uint32_t kAccentCyan = 0x38BDF8;

class ArcadeLabView final : public PhaseBView {
public:
    void OnShow(lv_obj_t* parent, PhaseBViewHost* host, const PhaseBStateSnapshot& snap) override {
        host_ = host;
        root_ = parent;
        const lv_font_t* font = host_->ActiveFont();

        // 1. 480x286 Game Arena at y = 34
        arena_ = lv_obj_create(root_);
        lv_obj_set_pos(arena_, 0, 34);
        lv_obj_set_size(arena_, FlappyXiaoRuiGame::kArenaWidth, FlappyXiaoRuiGame::kArenaHeight);
        lv_obj_set_style_radius(arena_, 0, 0);
        lv_obj_set_style_bg_color(arena_, lv_color_hex(kArenaBg), 0);
        lv_obj_set_style_bg_opa(arena_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(arena_, 0, 0);
        lv_obj_set_style_pad_all(arena_, 0, 0);
        lv_obj_remove_flag(arena_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(arena_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(arena_, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(arena_, ArenaTapCb, LV_EVENT_CLICKED, this);

        // Pipe pairs (3 pairs = 6 rects) for Flappy mode
        for (size_t i = 0; i < FlappyXiaoRuiGame::kMaxPipes; ++i) {
            for (int part = 0; part < 2; ++part) {
                lv_obj_t* p = lv_obj_create(arena_);
                lv_obj_set_style_radius(p, 4, 0);
                lv_obj_set_style_bg_color(p, lv_color_hex(kPipeGreen), 0);
                lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
                lv_obj_set_style_border_width(p, 2, 0);
                lv_obj_set_style_border_color(p, lv_color_hex(kPipeBorder), 0);
                lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
                lv_obj_remove_flag(p, LV_OBJ_FLAG_CLICKABLE);
                lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
                if (part == 0) pipe_top_[i] = p;
                else pipe_bot_[i] = p;
            }
        }

        // Collectible Star target for TiltStar mode
        star_obj_ = lv_obj_create(arena_);
        lv_obj_set_size(star_obj_, static_cast<int32_t>(TiltStarGame::kStarRadius * 2.0f),
                        static_cast<int32_t>(TiltStarGame::kStarRadius * 2.0f));
        lv_obj_set_style_radius(star_obj_, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(star_obj_, lv_color_hex(kStarGold), 0);
        lv_obj_set_style_bg_opa(star_obj_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(star_obj_, 2, 0);
        lv_obj_set_style_border_color(star_obj_, lv_color_hex(0xFEF08A), 0);
        lv_obj_remove_flag(star_obj_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(star_obj_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(star_obj_, LV_OBJ_FLAG_HIDDEN);

        // Player sprite (44x44 s5_game_icon.png RGB565A8)
        player_img_ = lv_image_create(arena_);
        lv_obj_set_size(player_img_, ui_assets::kS5GameIconWidth, ui_assets::kS5GameIconHeight);
        lv_obj_remove_flag(player_img_, LV_OBJ_FLAG_CLICKABLE);
        player_sprite_.LoadPng(host_, "s5_game_icon.png", player_img_);

        // Center prompt overlay
        prompt_label_ = lv_label_create(arena_);
        lv_obj_set_width(prompt_label_, 360);
        lv_obj_set_style_text_align(prompt_label_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_bg_color(prompt_label_, lv_color_hex(0x020617), 0);
        lv_obj_set_style_bg_opa(prompt_label_, LV_OPA_70, 0);
        lv_obj_set_style_text_font(prompt_label_, font, 0);
        lv_obj_set_style_text_color(prompt_label_, lv_color_hex(0xF8FAFC), 0);
        lv_obj_set_style_pad_hor(prompt_label_, 12, 0);
        lv_obj_set_style_pad_ver(prompt_label_, 6, 0);
        lv_obj_set_style_radius(prompt_label_, 10, 0);
        lv_obj_align(prompt_label_, LV_ALIGN_CENTER, 0, -24);
        lv_obj_remove_flag(prompt_label_, LV_OBJ_FLAG_CLICKABLE);

        // 2. Top 34 px mode switcher & diagnostics button bar
        top_bar_ = lv_obj_create(root_);
        lv_obj_set_pos(top_bar_, 0, 0);
        lv_obj_set_size(top_bar_, LV_HOR_RES, 34);
        lv_obj_set_style_radius(top_bar_, 0, 0);
        lv_obj_set_style_bg_color(top_bar_, lv_color_hex(kTopBarBg), 0);
        lv_obj_set_style_bg_opa(top_bar_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(top_bar_, 1, 0);
        lv_obj_set_style_border_side(top_bar_, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_color(top_bar_, lv_color_hex(0x1E293B), 0);
        lv_obj_set_style_pad_all(top_bar_, 0, 0);
        lv_obj_remove_flag(top_bar_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(top_bar_, LV_OBJ_FLAG_CLICKABLE);

        auto make_tab = [this, font](int x, int w, const char* txt, lv_event_cb_t cb,
                                     lv_obj_t** out_lbl) -> lv_obj_t* {
            lv_obj_t* btn = lv_obj_create(top_bar_);
            lv_obj_set_pos(btn, x, 4);
            lv_obj_set_size(btn, w, 26);
            lv_obj_set_style_radius(btn, 6, 0);
            lv_obj_set_style_border_width(btn, 1, 0);
            lv_obj_set_style_pad_all(btn, 0, 0);
            lv_obj_remove_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_flag(btn, LV_OBJ_FLAG_EVENT_BUBBLE);
            lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, this);

            lv_obj_t* lbl = lv_label_create(btn);
            lv_obj_set_style_text_font(lbl, font, 0);
            lv_obj_set_style_text_color(lbl, lv_color_hex(0xF8FAFC), 0);
            lv_label_set_text(lbl, txt);
            lv_obj_center(lbl);
            if (out_lbl != nullptr) *out_lbl = lbl;
            return btn;
        };

        flappy_tab_ = make_tab(6, 98, "穿管 Flappy", SelectFlappyCb, &flappy_tab_lbl_);
        tilt_tab_ = make_tab(108, 96, "陀螺吃星", SelectTiltCb, &tilt_tab_lbl_);

        score_label_ = lv_label_create(top_bar_);
        lv_obj_set_pos(score_label_, 208, 7);
        lv_obj_set_width(score_label_, 172);
        lv_obj_set_style_text_align(score_label_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(score_label_, font, 0);
        lv_obj_set_style_text_color(score_label_, lv_color_hex(kStarGold), 0);
        lv_label_set_text(score_label_, "得分 0");

        diag_btn_ = make_tab(386, 88, LV_SYMBOL_SETTINGS " 诊断", ToggleDrawerCb, &diag_btn_lbl_);

        // 3. Collapsible Geek Diagnostics Drawer (hidden by default)
        drawer_ = lv_obj_create(root_);
        lv_obj_set_pos(drawer_, 168, 36);
        lv_obj_set_size(drawer_, 306, 266);
        lv_obj_set_style_radius(drawer_, 10, 0);
        lv_obj_set_style_bg_color(drawer_, lv_color_hex(0x0B1120), 0);
        lv_obj_set_style_bg_opa(drawer_, LV_OPA_90, 0);
        lv_obj_set_style_border_width(drawer_, 1, 0);
        lv_obj_set_style_border_color(drawer_, lv_color_hex(kAccentCyan), 0);
        lv_obj_set_style_pad_all(drawer_, 8, 0);
        lv_obj_remove_flag(drawer_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(drawer_, LV_OBJ_FLAG_HIDDEN);

        diag_stats_label_ = lv_label_create(drawer_);
        lv_obj_set_pos(diag_stats_label_, 2, 0);
        lv_obj_set_width(diag_stats_label_, 286);
        lv_obj_set_style_text_font(diag_stats_label_, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(diag_stats_label_, lv_color_hex(0xBAE6FD), 0);
        lv_label_set_text(diag_stats_label_, "RSSI --  SRAM --  PSRAM --");

        cam_flip_label_ = lv_label_create(drawer_);
        lv_obj_set_pos(cam_flip_label_, 2, 46);
        lv_obj_set_width(cam_flip_label_, 210);
        lv_obj_set_style_text_font(cam_flip_label_, font, 0);
        lv_obj_set_style_text_color(cam_flip_label_, lv_color_hex(0xF8FAFC), 0);
        lv_label_set_text(cam_flip_label_, "摄像头翻转");

        cam_flip_sw_ = lv_switch_create(drawer_);
        lv_obj_set_pos(cam_flip_sw_, 236, 44);
        lv_obj_set_size(cam_flip_sw_, 48, 24);
        lv_obj_add_flag(cam_flip_sw_, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(cam_flip_sw_, CamFlipSwitchCb, LV_EVENT_VALUE_CHANGED, this);

        for (int i = 0; i < 6; ++i) {
            log_labels_[i] = lv_label_create(drawer_);
            lv_obj_set_pos(log_labels_[i], 2, 78 + i * 28);
            lv_obj_set_size(log_labels_[i], 286, 26);
            lv_label_set_long_mode(log_labels_[i], LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_font(log_labels_[i], font, 0);
            lv_obj_set_style_text_color(log_labels_[i], lv_color_hex(0xCBD5E1), 0);
            lv_label_set_text(log_labels_[i], "");
        }

        last_step_ms_ = snap.now_ms;
        last_snap_ = snap;
        ApplyModeLocked(false);
        UpdateDiagnosticsLocked(snap);
        RenderGameLocked();
    }

    void OnHide() override {
        if (host_ != nullptr) {
            host_->TiltGame().SetActive(false);
            host_->SetGameImuFlags(false, false);
        }
        player_sprite_.Unload(true);
        root_ = nullptr;
        arena_ = nullptr;
        for (auto*& p : pipe_top_) p = nullptr;
        for (auto*& p : pipe_bot_) p = nullptr;
        star_obj_ = nullptr;
        player_img_ = nullptr;
        prompt_label_ = nullptr;
        top_bar_ = nullptr;
        flappy_tab_ = nullptr;
        flappy_tab_lbl_ = nullptr;
        tilt_tab_ = nullptr;
        tilt_tab_lbl_ = nullptr;
        score_label_ = nullptr;
        diag_btn_ = nullptr;
        diag_btn_lbl_ = nullptr;
        drawer_ = nullptr;
        diag_stats_label_ = nullptr;
        cam_flip_label_ = nullptr;
        cam_flip_sw_ = nullptr;
        for (auto*& l : log_labels_) l = nullptr;
    }

    void OnFastTick(const PhaseBStateSnapshot& snap) override {
        if (host_ == nullptr) return;
        last_snap_ = snap;
        const uint64_t now_ms = snap.now_ms;
        const uint32_t dt_ms =
            (now_ms > last_step_ms_) ? static_cast<uint32_t>(std::min<uint64_t>(now_ms - last_step_ms_, 60ULL))
                                     : 33U;
        last_step_ms_ = now_ms;

        if (!tilt_mode_ && !drawer_open_) {
            host_->FlappyGame().StepMs(dt_ms);
        }
        RenderGameLocked();
    }

    void OnSlowTick(const PhaseBStateSnapshot& snap) override {
        last_snap_ = snap;
        if (drawer_open_) {
            UpdateDiagnosticsLocked(snap);
        }
    }

    void OnStateChanged(const PhaseBStateSnapshot& snap) override {
        last_snap_ = snap;
        if (drawer_open_) {
            UpdateDiagnosticsLocked(snap);
        }
    }

    void OnImuSample(int16_t ax_mg, int16_t ay_mg, int16_t az_mg, bool rotated_180) override {
        (void)az_mg;
        if (host_ == nullptr || !tilt_mode_ || drawer_open_) return;
        host_->TiltGame().StepImu(ax_mg, ay_mg, rotated_180);
    }

    void OnFontChanged(const lv_font_t* font) override {
        if (prompt_label_) lv_obj_set_style_text_font(prompt_label_, font, 0);
        if (flappy_tab_lbl_) lv_obj_set_style_text_font(flappy_tab_lbl_, font, 0);
        if (tilt_tab_lbl_) lv_obj_set_style_text_font(tilt_tab_lbl_, font, 0);
        if (score_label_) lv_obj_set_style_text_font(score_label_, font, 0);
        if (diag_btn_lbl_) lv_obj_set_style_text_font(diag_btn_lbl_, font, 0);
        if (cam_flip_label_) lv_obj_set_style_text_font(cam_flip_label_, font, 0);
        for (auto* l : log_labels_) {
            if (l) lv_obj_set_style_text_font(l, font, 0);
        }
    }

private:
    void ApplyModeLocked(bool tilt) {
        tilt_mode_ = tilt;
        if (host_ != nullptr) {
            host_->TiltGame().SetActive(tilt_mode_);
            host_->SetGameImuFlags(tilt_mode_, tilt_mode_);
        }
        if (flappy_tab_ != nullptr && tilt_tab_ != nullptr) {
            lv_obj_set_style_bg_color(flappy_tab_,
                                      lv_color_hex(!tilt_mode_ ? 0x0284C7 : 0x1E293B), 0);
            lv_obj_set_style_border_color(flappy_tab_,
                                          lv_color_hex(!tilt_mode_ ? kAccentCyan : 0x334155), 0);
            lv_obj_set_style_bg_color(tilt_tab_,
                                      lv_color_hex(tilt_mode_ ? 0x0284C7 : 0x1E293B), 0);
            lv_obj_set_style_border_color(tilt_tab_,
                                          lv_color_hex(tilt_mode_ ? kAccentCyan : 0x334155), 0);
        }
        if (star_obj_ != nullptr) {
            if (tilt_mode_) lv_obj_remove_flag(star_obj_, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(star_obj_, LV_OBJ_FLAG_HIDDEN);
        }
        if (tilt_mode_) {
            for (size_t i = 0; i < FlappyXiaoRuiGame::kMaxPipes; ++i) {
                if (pipe_top_[i]) lv_obj_add_flag(pipe_top_[i], LV_OBJ_FLAG_HIDDEN);
                if (pipe_bot_[i]) lv_obj_add_flag(pipe_bot_[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
        RenderGameLocked();
    }

    void RenderGameLocked() {
        if (host_ == nullptr || player_img_ == nullptr) return;
        char sbuf[40];
        if (tilt_mode_) {
            const auto& g = host_->TiltGame();
            lv_obj_set_pos(player_img_, static_cast<int32_t>(std::lround(g.player_x())),
                           static_cast<int32_t>(std::lround(g.player_y())));
            if (star_obj_ != nullptr) {
                lv_obj_set_pos(star_obj_,
                               static_cast<int32_t>(std::lround(g.star_x() - TiltStarGame::kStarRadius)),
                               static_cast<int32_t>(std::lround(g.star_y() - TiltStarGame::kStarRadius)));
            }
            std::snprintf(sbuf, sizeof(sbuf), "吃星 %u  最高 %u",
                          static_cast<unsigned>(g.score()),
                          static_cast<unsigned>(g.high_score()));
            if (prompt_label_ != nullptr) {
                lv_obj_add_flag(prompt_label_, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            const auto& g = host_->FlappyGame();
            lv_obj_set_pos(player_img_, static_cast<int32_t>(std::lround(g.player_x())),
                           static_cast<int32_t>(std::lround(g.player_y())));
            const auto& pipes = g.pipes();
            for (size_t i = 0; i < FlappyXiaoRuiGame::kMaxPipes; ++i) {
                const auto& p = pipes[i];
                if (!p.active || pipe_top_[i] == nullptr || pipe_bot_[i] == nullptr) {
                    if (pipe_top_[i]) lv_obj_add_flag(pipe_top_[i], LV_OBJ_FLAG_HIDDEN);
                    if (pipe_bot_[i]) lv_obj_add_flag(pipe_bot_[i], LV_OBJ_FLAG_HIDDEN);
                    continue;
                }
                const int32_t px = static_cast<int32_t>(std::lround(p.x));
                const int32_t pw = static_cast<int32_t>(FlappyXiaoRuiGame::kPipeWidth);
                const int32_t top_h = std::max<int32_t>(
                    0, static_cast<int32_t>(std::lround(p.gap_center_y - FlappyXiaoRuiGame::kPipeGap * 0.5f)));
                const int32_t bot_y = static_cast<int32_t>(
                    std::lround(p.gap_center_y + FlappyXiaoRuiGame::kPipeGap * 0.5f));
                const int32_t bot_h =
                    std::max<int32_t>(0, FlappyXiaoRuiGame::kArenaHeight - bot_y);

                lv_obj_set_pos(pipe_top_[i], px, 0);
                lv_obj_set_size(pipe_top_[i], pw, top_h);
                lv_obj_remove_flag(pipe_top_[i], LV_OBJ_FLAG_HIDDEN);

                lv_obj_set_pos(pipe_bot_[i], px, bot_y);
                lv_obj_set_size(pipe_bot_[i], pw, bot_h);
                lv_obj_remove_flag(pipe_bot_[i], LV_OBJ_FLAG_HIDDEN);
            }
            std::snprintf(sbuf, sizeof(sbuf), "穿管 %u  最高 %u",
                          static_cast<unsigned>(g.score()),
                          static_cast<unsigned>(g.high_score()));
            if (prompt_label_ != nullptr) {
                if (g.state() == FlappyXiaoRuiGame::State::kReady) {
                    lv_label_set_text(prompt_label_, "点击屏幕开始穿管飞翔！");
                    lv_obj_remove_flag(prompt_label_, LV_OBJ_FLAG_HIDDEN);
                } else if (g.state() == FlappyXiaoRuiGame::State::kGameOver) {
                    char obuf[64];
                    std::snprintf(obuf, sizeof(obuf), "碰撞！得分 %u · 点击重新开始",
                                  static_cast<unsigned>(g.score()));
                    lv_label_set_text(prompt_label_, obuf);
                    lv_obj_remove_flag(prompt_label_, LV_OBJ_FLAG_HIDDEN);
                } else {
                    lv_obj_add_flag(prompt_label_, LV_OBJ_FLAG_HIDDEN);
                }
            }
        }
        if (score_label_ != nullptr) {
            lv_label_set_text(score_label_, sbuf);
        }
    }

    void UpdateDiagnosticsLocked(const PhaseBStateSnapshot& snap) {
        if (drawer_ == nullptr) return;
        if (diag_stats_label_ != nullptr) {
            char buf[160];
            if (snap.telemetry.has_battery) {
                std::snprintf(buf, sizeof(buf),
                              "RSSI %d  SRAM %uK  PSRAM %uK\nTX %u  RX %u  BAT %u%%%s  BL %u%%",
                              snap.telemetry.wifi_rssi,
                              static_cast<unsigned>(snap.telemetry.free_sram_kb),
                              static_cast<unsigned>(snap.telemetry.free_psram_kb),
                              static_cast<unsigned>(snap.telemetry.uplink_chunks),
                              static_cast<unsigned>(snap.telemetry.playback_chunks),
                              static_cast<unsigned>(snap.telemetry.battery_pct),
                              snap.telemetry.charging ? "+" : "",
                              static_cast<unsigned>(snap.brightness_pct));
            } else {
                std::snprintf(buf, sizeof(buf),
                              "RSSI %d  SRAM %uK  PSRAM %uK\nTX %u  RX %u  BL %u%%",
                              snap.telemetry.wifi_rssi,
                              static_cast<unsigned>(snap.telemetry.free_sram_kb),
                              static_cast<unsigned>(snap.telemetry.free_psram_kb),
                              static_cast<unsigned>(snap.telemetry.uplink_chunks),
                              static_cast<unsigned>(snap.telemetry.playback_chunks),
                              static_cast<unsigned>(snap.brightness_pct));
            }
            lv_label_set_text(diag_stats_label_, buf);
        }
        if (cam_flip_label_ != nullptr) {
            char cbuf[64];
            if (snap.camera_ready) {
                std::snprintf(cbuf, sizeof(cbuf), "相机 %s 翻转",
                              snap.camera_sensor_name.empty() ? "就绪"
                                                              : snap.camera_sensor_name.c_str());
            } else {
                std::snprintf(cbuf, sizeof(cbuf), "相机未接 (翻转开关)");
            }
            lv_label_set_text(cam_flip_label_, cbuf);
        }
        if (cam_flip_sw_ != nullptr) {
            updating_switch_ = true;
            if (snap.camera_flipped) lv_obj_add_state(cam_flip_sw_, LV_STATE_CHECKED);
            else lv_obj_remove_state(cam_flip_sw_, LV_STATE_CHECKED);
            updating_switch_ = false;
        }

        const size_t n = UiLog::GetInstance().Snapshot(log_snap_, 6);
        char lbuf[128];
        for (int i = 0; i < 6; ++i) {
            if (log_labels_[i] == nullptr) continue;
            if (static_cast<size_t>(i) < n) {
                const UiLogLine& l = log_snap_[i];
                if (l.repeat > 0) {
                    std::snprintf(lbuf, sizeof(lbuf), "[%s] %s x%u", l.tag, l.text,
                                  static_cast<unsigned>(l.repeat + 1));
                } else {
                    std::snprintf(lbuf, sizeof(lbuf), "[%s] %s", l.tag, l.text);
                }
                lv_label_set_text(log_labels_[i], lbuf);
            } else {
                lv_label_set_text(log_labels_[i], "");
            }
        }
    }

    static void ArenaTapCb(lv_event_t* e) {
        auto* self = static_cast<ArcadeLabView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard() || self->drawer_open_) {
            return;
        }
        self->host_->NotifyTouchActivity();
        if (self->tilt_mode_) {
            self->host_->TiltGame().Reset();
        } else {
            auto& g = self->host_->FlappyGame();
            if (g.state() == FlappyXiaoRuiGame::State::kGameOver) {
                g.RestartAndFlap();
            } else {
                g.Flap();
            }
        }
        self->RenderGameLocked();
    }

    static void SelectFlappyCb(lv_event_t* e) {
        auto* self = static_cast<ArcadeLabView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->ApplyModeLocked(false);
    }

    static void SelectTiltCb(lv_event_t* e) {
        auto* self = static_cast<ArcadeLabView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->ApplyModeLocked(true);
    }

    static void ToggleDrawerCb(lv_event_t* e) {
        auto* self = static_cast<ArcadeLabView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr || self->drawer_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->drawer_open_ = !self->drawer_open_;
        if (self->drawer_open_) {
            self->UpdateDiagnosticsLocked(self->last_snap_);
            lv_obj_remove_flag(self->drawer_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(self->drawer_);
            lv_obj_set_style_bg_color(self->diag_btn_, lv_color_hex(0x0284C7), 0);
        } else {
            lv_obj_add_flag(self->drawer_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_bg_color(self->diag_btn_, lv_color_hex(0x1E293B), 0);
        }
    }

    static void CamFlipSwitchCb(lv_event_t* e) {
        auto* self = static_cast<ArcadeLabView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr || self->updating_switch_) return;
        if (self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        const bool checked = lv_obj_has_state(self->cam_flip_sw_, LV_STATE_CHECKED);
        self->host_->RequestCameraFlipToggle(checked);
    }

    PhaseBViewHost* host_ = nullptr;
    lv_obj_t* root_ = nullptr;
    lv_obj_t* arena_ = nullptr;
    lv_obj_t* pipe_top_[FlappyXiaoRuiGame::kMaxPipes] = {};
    lv_obj_t* pipe_bot_[FlappyXiaoRuiGame::kMaxPipes] = {};
    lv_obj_t* star_obj_ = nullptr;
    lv_obj_t* player_img_ = nullptr;
    lv_obj_t* prompt_label_ = nullptr;

    lv_obj_t* top_bar_ = nullptr;
    lv_obj_t* flappy_tab_ = nullptr;
    lv_obj_t* flappy_tab_lbl_ = nullptr;
    lv_obj_t* tilt_tab_ = nullptr;
    lv_obj_t* tilt_tab_lbl_ = nullptr;
    lv_obj_t* score_label_ = nullptr;
    lv_obj_t* diag_btn_ = nullptr;
    lv_obj_t* diag_btn_lbl_ = nullptr;

    lv_obj_t* drawer_ = nullptr;
    lv_obj_t* diag_stats_label_ = nullptr;
    lv_obj_t* cam_flip_label_ = nullptr;
    lv_obj_t* cam_flip_sw_ = nullptr;
    lv_obj_t* log_labels_[6] = {};

    ManagedRgb565A8Sprite player_sprite_;
    PhaseBStateSnapshot last_snap_;
    UiLogLine log_snap_[6];
    bool tilt_mode_ = false;
    bool drawer_open_ = false;
    bool updating_switch_ = false;
    uint64_t last_step_ms_ = 0;
};

}  // namespace

std::unique_ptr<PhaseBView> CreateArcadeLabView() {
    return std::make_unique<ArcadeLabView>();
}

}  // namespace hm
