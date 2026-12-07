// SPDX-License-Identifier: AGPL-3.0-only
// Screen 2: XiaoRui-chan Neon Voice Stage v3 (zero emoji, pure vector icons,
// top-left clock+weather chip, top-right mute pill + geometric battery, live 6-band EQ,
// center full-body clickable XiaoRui with spring hop, and bottom music/subtitle dock).

#include "phase_b_view.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace hm {

namespace {

const char* PoseFilenameS2(XiaoRuiPose pose) {
    switch (pose) {
        case XiaoRuiPose::kSpeak:
            return "s2_pose_speak.png";
        case XiaoRuiPose::kMusicThink:
            return "s2_pose_music_think.png";
        case XiaoRuiPose::kSleep:
            return "s2_pose_sleep.png";
        case XiaoRuiPose::kIdle:
        default:
            return "s2_pose_idle.png";
    }
}

const char* DiffFilenameS2(XiaoRuiDiffExpression diff) {
    switch (diff) {
        case XiaoRuiDiffExpression::kBlink:
            return "s2_diff_blink.png";
        case XiaoRuiDiffExpression::kMouthMid:
            return "s2_diff_mouth_mid.png";
        case XiaoRuiDiffExpression::kMouthWide:
            return "s2_diff_mouth_wide.png";
        case XiaoRuiDiffExpression::kWink:
            return "s2_diff_wink.png";
        default:
            return nullptr;
    }
}

const char* DockDefaultText(XiaoRuiVoiceState state) {
    switch (state) {
        case XiaoRuiVoiceState::kListening:
        case XiaoRuiVoiceState::kWake:
            return "正在聆听你的声音…";
        case XiaoRuiVoiceState::kThinking:
            return "小瑞正在认真思考中…";
        case XiaoRuiVoiceState::kSpeaking:
            return "小瑞正在回复…";
        case XiaoRuiVoiceState::kMusic:
            return "音乐律动中 · 点击静音可随时切麦";
        case XiaoRuiVoiceState::kMuted:
            return "麦克风已静音 · 点击右上角恢复开麦";
        case XiaoRuiVoiceState::kError:
            return "连接异常 · 正在尝试重连";
        case XiaoRuiVoiceState::kIdle:
        default:
            return "声波律动就绪 · 点小瑞互动或呼唤小瑞";
    }
}

class AnimePopView final : public PhaseBView {
public:
    void OnShow(lv_obj_t* parent, PhaseBViewHost* host, const PhaseBStateSnapshot& snap) override {
        host_ = host;
        root_ = parent;
        const lv_font_t* font = host_->ActiveFont();

        // 1. Dark pop stage backdrop (480x320)
        bg_img_ = lv_image_create(root_);
        lv_obj_set_pos(bg_img_, 0, 0);
        lv_obj_set_size(bg_img_, LV_HOR_RES, LV_VER_RES);
        lv_obj_remove_flag(bg_img_, LV_OBJ_FLAG_CLICKABLE);
        bg_asset_.LoadJpeg(host_, "s2_bg.jpg", bg_img_);

        // Top & bottom atmospheric scrims for clear legibility
        top_scrim_ = lv_obj_create(root_);
        lv_obj_set_pos(top_scrim_, 0, 0);
        lv_obj_set_size(top_scrim_, LV_HOR_RES, 76);
        lv_obj_set_style_radius(top_scrim_, 0, 0);
        lv_obj_set_style_border_width(top_scrim_, 0, 0);
        lv_obj_set_style_bg_color(top_scrim_, lv_color_hex(0x0B0F1C), 0);
        lv_obj_set_style_bg_grad_color(top_scrim_, lv_color_hex(0x0B0F1C), 0);
        lv_obj_set_style_bg_grad_dir(top_scrim_, LV_GRAD_DIR_VER, 0);
        lv_obj_set_style_bg_opa(top_scrim_, LV_OPA_70, 0);
        lv_obj_set_style_bg_grad_opa(top_scrim_, LV_OPA_TRANSP, 0);
        lv_obj_remove_flag(top_scrim_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(top_scrim_, LV_OBJ_FLAG_CLICKABLE);

        // 2. Left 6-bar real-time audio spectrum equalizer
        for (int i = 0; i < 6; ++i) {
            bars_[i] = lv_obj_create(root_);
            lv_obj_set_style_radius(bars_[i], 3, 0);
            lv_obj_set_style_border_width(bars_[i], 0, 0);
            lv_obj_set_style_bg_color(
                bars_[i], lv_color_hex((i % 2 == 0) ? 0x38BDF8 : 0xA855F7), 0);
            lv_obj_set_style_bg_opa(bars_[i], LV_OPA_90, 0);
            lv_obj_remove_flag(bars_[i], LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_remove_flag(bars_[i], LV_OBJ_FLAG_CLICKABLE);
            smooth_bars_[i] = 10.0f;
            lv_obj_set_pos(bars_[i], 20 + i * 11, 168);
            lv_obj_set_size(bars_[i], 6, 10);
        }

        // 3. Center stage full-body interactive XiaoRui chibi (210x250)
        char_group_ = lv_obj_create(root_);
        lv_obj_set_pos(char_group_, 135, 34);
        lv_obj_set_size(char_group_, ui_assets::kS2PoseWidth, ui_assets::kS2PoseHeight);
        lv_obj_set_style_bg_opa(char_group_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(char_group_, 0, 0);
        lv_obj_set_style_pad_all(char_group_, 0, 0);
        lv_obj_remove_flag(char_group_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(char_group_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(char_group_, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(char_group_, CharTapCb, LV_EVENT_CLICKED, this);

        pose_img_ = lv_image_create(char_group_);
        lv_obj_set_pos(pose_img_, 0, 0);
        lv_obj_remove_flag(pose_img_, LV_OBJ_FLAG_CLICKABLE);

        diff_img_ = lv_image_create(char_group_);
        lv_obj_set_pos(diff_img_, ui_assets::kS2DiffOffsetX, ui_assets::kS2DiffOffsetY);
        lv_obj_remove_flag(diff_img_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(diff_img_, LV_OBJ_FLAG_HIDDEN);

        fx_img_ = lv_image_create(root_);
        lv_obj_set_pos(fx_img_, 228, 44);
        lv_obj_remove_flag(fx_img_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(fx_img_, LV_OBJ_FLAG_HIDDEN);

        // 4. Top-left compact pill: Online dot + HH:MM + optional Weather icon & temp
        left_chip_ = lv_obj_create(root_);
        lv_obj_set_pos(left_chip_, 14, 12);
        lv_obj_set_size(left_chip_, LV_SIZE_CONTENT, 34);
        lv_obj_set_style_radius(left_chip_, 17, 0);
        lv_obj_set_style_bg_color(left_chip_, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_bg_opa(left_chip_, LV_OPA_80, 0);
        lv_obj_set_style_border_width(left_chip_, 1, 0);
        lv_obj_set_style_border_color(left_chip_, lv_color_hex(0x38BDF8), 0);
        lv_obj_set_style_border_opa(left_chip_, LV_OPA_40, 0);
        lv_obj_set_style_pad_hor(left_chip_, 12, 0);
        lv_obj_set_style_pad_ver(left_chip_, 0, 0);
        lv_obj_set_style_pad_column(left_chip_, 7, 0);
        lv_obj_set_flex_flow(left_chip_, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(left_chip_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_remove_flag(left_chip_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(left_chip_, LV_OBJ_FLAG_CLICKABLE);

        link_dot_ = lv_obj_create(left_chip_);
        lv_obj_set_size(link_dot_, 8, 8);
        lv_obj_set_style_radius(link_dot_, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(link_dot_, 0, 0);
        lv_obj_remove_flag(link_dot_, LV_OBJ_FLAG_CLICKABLE);

        clock_label_ = lv_label_create(left_chip_);
        lv_obj_set_style_text_font(clock_label_, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(clock_label_, lv_color_hex(0xF8FAFC), 0);
        lv_label_set_text(clock_label_, "--:--");

        wx_icon_img_ = lv_image_create(left_chip_);
        lv_obj_remove_flag(wx_icon_img_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(wx_icon_img_, LV_OBJ_FLAG_HIDDEN);

        wx_temp_label_ = lv_label_create(left_chip_);
        lv_obj_set_style_text_font(wx_temp_label_, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(wx_temp_label_, lv_color_hex(0xBAE6FD), 0);
        lv_label_set_text(wx_temp_label_, "");
        lv_obj_add_flag(wx_temp_label_, LV_OBJ_FLAG_HIDDEN);

        // 5. Top-right controls: Mute Pill + compact geometric battery chip
        right_row_ = lv_obj_create(root_);
        lv_obj_set_pos(right_row_, 260, 12);
        lv_obj_set_size(right_row_, 206, 36);
        lv_obj_set_style_bg_opa(right_row_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(right_row_, 0, 0);
        lv_obj_set_style_pad_all(right_row_, 0, 0);
        lv_obj_set_style_pad_column(right_row_, 8, 0);
        lv_obj_set_flex_flow(right_row_, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(right_row_, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_remove_flag(right_row_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(right_row_, LV_OBJ_FLAG_CLICKABLE);

        mute_btn_ = lv_obj_create(right_row_);
        lv_obj_set_size(mute_btn_, 92, 34);
        lv_obj_set_ext_click_area(mute_btn_, 8);
        lv_obj_set_style_radius(mute_btn_, 17, 0);
        lv_obj_set_style_bg_color(mute_btn_, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_bg_opa(mute_btn_, LV_OPA_80, 0);
        lv_obj_set_style_border_width(mute_btn_, 1, 0);
        lv_obj_set_style_border_color(mute_btn_, lv_color_hex(0x38BDF8), 0);
        lv_obj_set_style_pad_all(mute_btn_, 0, 0);
        lv_obj_remove_flag(mute_btn_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(mute_btn_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(mute_btn_, MuteClickCb, LV_EVENT_CLICKED, this);

        mute_icon_img_ = lv_image_create(mute_btn_);
        lv_obj_set_pos(mute_icon_img_, 10, 7);
        lv_obj_remove_flag(mute_icon_img_, LV_OBJ_FLAG_CLICKABLE);

        mute_label_ = lv_label_create(mute_btn_);
        lv_obj_set_pos(mute_label_, 33, 7);
        lv_obj_set_style_text_font(mute_label_, font, 0);
        lv_obj_set_style_text_color(mute_label_, lv_color_hex(0xE0F2FE), 0);
        lv_label_set_text(mute_label_, "开麦");

        bat_chip_ = lv_obj_create(right_row_);
        lv_obj_set_size(bat_chip_, 74, 32);
        lv_obj_set_style_radius(bat_chip_, 16, 0);
        lv_obj_set_style_bg_color(bat_chip_, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_bg_opa(bat_chip_, LV_OPA_80, 0);
        lv_obj_set_style_border_width(bat_chip_, 1, 0);
        lv_obj_set_style_border_color(bat_chip_, lv_color_hex(0x38BDF8), 0);
        lv_obj_set_style_border_opa(bat_chip_, LV_OPA_40, 0);
        lv_obj_set_style_pad_all(bat_chip_, 0, 0);
        lv_obj_remove_flag(bat_chip_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(bat_chip_, LV_OBJ_FLAG_CLICKABLE);

        bat_shell_ = lv_obj_create(bat_chip_);
        lv_obj_set_pos(bat_shell_, 10, 10);
        lv_obj_set_size(bat_shell_, 17, 10);
        lv_obj_set_style_radius(bat_shell_, 2, 0);
        lv_obj_set_style_bg_opa(bat_shell_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(bat_shell_, 1, 0);
        lv_obj_set_style_border_color(bat_shell_, lv_color_hex(0x93C5FD), 0);
        lv_obj_set_style_pad_all(bat_shell_, 0, 0);
        lv_obj_remove_flag(bat_shell_, LV_OBJ_FLAG_CLICKABLE);

        bat_fill_ = lv_obj_create(bat_shell_);
        lv_obj_set_pos(bat_fill_, 2, 2);
        lv_obj_set_size(bat_fill_, 9, 4);
        lv_obj_set_style_radius(bat_fill_, 1, 0);
        lv_obj_set_style_bg_color(bat_fill_, lv_color_hex(0x38BDF8), 0);
        lv_obj_set_style_bg_opa(bat_fill_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(bat_fill_, 0, 0);
        lv_obj_remove_flag(bat_fill_, LV_OBJ_FLAG_CLICKABLE);

        bat_label_ = lv_label_create(bat_chip_);
        lv_obj_set_pos(bat_label_, 32, 7);
        lv_obj_set_style_text_font(bat_label_, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(bat_label_, lv_color_hex(0xE2E8F0), 0);
        lv_label_set_text(bat_label_, "");

        // 6. Bottom neon music & voice dock (strictly above 5-dot bar)
        dock_ = lv_obj_create(root_);
        lv_obj_set_pos(dock_, 16, 246);
        lv_obj_set_size(dock_, 448, 42);
        lv_obj_set_style_radius(dock_, 12, 0);
        lv_obj_set_style_bg_color(dock_, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_bg_opa(dock_, LV_OPA_80, 0);
        lv_obj_set_style_border_width(dock_, 1, 0);
        lv_obj_set_style_border_color(dock_, lv_color_hex(0xA855F7), 0);
        lv_obj_set_style_border_opa(dock_, LV_OPA_50, 0);
        lv_obj_set_style_pad_all(dock_, 0, 0);
        lv_obj_remove_flag(dock_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(dock_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(dock_, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(dock_, TapActionCb, LV_EVENT_CLICKED, this);

        music_icon_img_ = lv_image_create(dock_);
        lv_obj_set_pos(music_icon_img_, 12, 11);
        lv_obj_remove_flag(music_icon_img_, LV_OBJ_FLAG_CLICKABLE);
        music_icon_.LoadPng(host_, "ic_music.png", music_icon_img_);

        dock_label_ = lv_label_create(dock_);
        lv_obj_set_pos(dock_label_, 38, 10);
        lv_obj_set_size(dock_label_, 396, 22);
        lv_label_set_long_mode(dock_label_, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(dock_label_, font, 0);
        lv_obj_set_style_text_color(dock_label_, lv_color_hex(0xF8FAFC), 0);
        lv_label_set_text(dock_label_, "声波律动就绪 · 点小瑞互动或呼唤小瑞");

        UpdateCharacterLocked(snap);
        UpdateStatusLocked(snap);
        UpdateWaveLocked(snap);
    }

    void OnHide() override {
        diff_cache_.UnloadAll(true);
        pose_sprite_.Unload(true);
        bg_asset_.Unload(true);
        mic_icon_.Unload(true);
        music_icon_.Unload(true);
        wx_icon_.Unload(true);
        fx_icon_.Unload(true);
        root_ = nullptr;
        bg_img_ = nullptr;
        top_scrim_ = nullptr;
        char_group_ = nullptr;
        pose_img_ = nullptr;
        diff_img_ = nullptr;
        fx_img_ = nullptr;
        left_chip_ = nullptr;
        link_dot_ = nullptr;
        clock_label_ = nullptr;
        wx_icon_img_ = nullptr;
        wx_temp_label_ = nullptr;
        right_row_ = nullptr;
        mute_btn_ = nullptr;
        mute_icon_img_ = nullptr;
        mute_label_ = nullptr;
        bat_chip_ = nullptr;
        bat_shell_ = nullptr;
        bat_fill_ = nullptr;
        bat_label_ = nullptr;
        dock_ = nullptr;
        music_icon_img_ = nullptr;
        dock_label_ = nullptr;
        for (auto*& b : bars_) b = nullptr;
    }

    void OnFastTick(const PhaseBStateSnapshot& snap) override {
        UpdateCharacterLocked(snap);
        UpdateWaveLocked(snap);
        UpdateDockLocked(snap);
    }

    void OnSlowTick(const PhaseBStateSnapshot& snap) override {
        UpdateStatusLocked(snap);
    }

    void OnStateChanged(const PhaseBStateSnapshot& snap) override {
        UpdateCharacterLocked(snap);
        UpdateStatusLocked(snap);
        UpdateDockLocked(snap);
    }

    void OnFontChanged(const lv_font_t* font) override {
        if (mute_label_) lv_obj_set_style_text_font(mute_label_, font, 0);
        if (dock_label_) lv_obj_set_style_text_font(dock_label_, font, 0);
    }

private:
    void UpdateCharacterLocked(const PhaseBStateSnapshot& snap) {
        if (host_ == nullptr || pose_img_ == nullptr || diff_img_ == nullptr) return;
        const auto& persona = host_->Persona();
        const XiaoRuiPose pose = persona.current_pose(snap.now_ms);
        const XiaoRuiDiffExpression diff = persona.current_diff(snap.now_ms);

        pose_sprite_.LoadPng(host_, PoseFilenameS2(pose), pose_img_);
        const char* diff_file = DiffFilenameS2(diff);
        if (diff_file != nullptr) {
            diff_cache_.ShowPng(host_, diff_file, diff_img_);
        } else {
            diff_cache_.HideOnly();
        }

        bounce_phase_ += 0.12f;
        if (bounce_phase_ > 6.2831853f) bounce_phase_ -= 6.2831853f;
        hop_vel_ += (-0.34f * hop_y_);
        hop_vel_ *= 0.72f;
        hop_y_ += hop_vel_;
        if (std::fabs(hop_y_) < 0.15f && std::fabs(hop_vel_) < 0.15f) {
            hop_y_ = 0.0f;
            hop_vel_ = 0.0f;
        }
        const int32_t amp = (snap.audio_energy > 25) ? 4 : 2;
        const int32_t y_ofs =
            static_cast<int32_t>(std::lround(std::sin(bounce_phase_) * static_cast<float>(amp) + hop_y_));
        if (char_group_ != nullptr) {
            lv_obj_set_y(char_group_, std::clamp<int32_t>(34 + y_ofs, 18, 44));
        }
        if (fx_img_ != nullptr && fx_ticks_ > 0) {
            --fx_ticks_;
            lv_obj_set_y(fx_img_, 46 - (20 - fx_ticks_));
            lv_obj_set_style_opa(fx_img_, static_cast<lv_opa_t>((fx_ticks_ * 255) / 20), 0);
            if (fx_ticks_ == 0) {
                lv_obj_add_flag(fx_img_, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    void UpdateStatusLocked(const PhaseBStateSnapshot& snap) {
        if (clock_label_ == nullptr || host_ == nullptr) return;
        const time_t now = std::time(nullptr);
        struct tm tm_buf = {};
        localtime_r(&now, &tm_buf);
        if (tm_buf.tm_year + 1900 >= 2024) {
            char tb[8];
            std::strftime(tb, sizeof(tb), "%H:%M", &tm_buf);
            lv_label_set_text(clock_label_, tb);
        } else {
            lv_label_set_text(clock_label_, "--:--");
        }

        lv_obj_set_style_bg_color(link_dot_, lv_color_hex(ServerLinkDotColor(snap.link_visual)), 0);

        if (wx_icon_img_ != nullptr && wx_temp_label_ != nullptr) {
            if (snap.weather.valid) {
                wx_icon_.LoadPng(host_, WeatherIconFilename(snap.weather.kind), wx_icon_img_);
                char wbuf[12];
                std::snprintf(wbuf, sizeof(wbuf), "%d°", static_cast<int>(snap.weather.temp_c));
                lv_label_set_text(wx_temp_label_, wbuf);
                lv_obj_remove_flag(wx_icon_img_, LV_OBJ_FLAG_HIDDEN);
                lv_obj_remove_flag(wx_temp_label_, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(wx_icon_img_, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(wx_temp_label_, LV_OBJ_FLAG_HIDDEN);
            }
        }

        if (mute_btn_ != nullptr && mute_icon_img_ != nullptr && mute_label_ != nullptr) {
            mic_icon_.LoadPng(host_, snap.muted ? "ic_mic_off.png" : "ic_mic_on_cyan.png",
                              mute_icon_img_);
            lv_label_set_text(mute_label_, snap.muted ? "已静音" : "开麦");
            lv_obj_set_style_bg_color(mute_btn_, lv_color_hex(snap.muted ? 0x7F1D1D : 0x0F172A), 0);
            lv_obj_set_style_border_color(mute_btn_,
                                          lv_color_hex(snap.muted ? 0xFB7185 : 0x38BDF8), 0);
            lv_obj_set_style_text_color(mute_label_,
                                        lv_color_hex(snap.muted ? 0xFFE4E6 : 0xE0F2FE), 0);
        }

        if (bat_chip_ != nullptr) {
            if (snap.telemetry.has_battery) {
                lv_obj_remove_flag(bat_chip_, LV_OBJ_FLAG_HIDDEN);
                const uint8_t pct = std::min<uint8_t>(snap.telemetry.battery_pct, 100);
                const int32_t fill_w = std::max<int32_t>(2, (static_cast<int32_t>(pct) * 11) / 100);
                lv_obj_set_width(bat_fill_, fill_w);
                lv_obj_set_style_bg_color(
                    bat_fill_, lv_color_hex((pct <= 20) ? 0xFB7185 : 0x38BDF8), 0);
                char mb[12];
                std::snprintf(mb, sizeof(mb), "%u%%", static_cast<unsigned>(pct));
                lv_label_set_text(bat_label_, mb);
            } else {
                lv_obj_add_flag(bat_chip_, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    void UpdateDockLocked(const PhaseBStateSnapshot& snap) {
        if (dock_label_ == nullptr || host_ == nullptr) return;
        const auto& persona = host_->Persona();
        if (snap.subtitle_active && !snap.subtitle_visible.empty()) {
            lv_label_set_text(dock_label_, snap.subtitle_visible.c_str());
        } else if (persona.is_poked(snap.now_ms)) {
            lv_label_set_text(dock_label_, "小瑞收到！随时准备听你指挥～");
        } else {
            lv_label_set_text(dock_label_, DockDefaultText(persona.effective_voice_state()));
        }
    }

    void UpdateWaveLocked(const PhaseBStateSnapshot& snap) {
        constexpr int32_t kMaxBarH = 68;
        constexpr int32_t kBaseBottomY = 180;
        for (int i = 0; i < 6; ++i) {
            if (bars_[i] == nullptr) continue;
            const float target =
                10.0f + (static_cast<float>(snap.audio_bands[i]) * static_cast<float>(kMaxBarH - 10)) /
                            100.0f;
            if (target > smooth_bars_[i]) {
                smooth_bars_[i] = target;
            } else {
                smooth_bars_[i] = smooth_bars_[i] * 0.78f + target * 0.22f;
            }
            const int32_t h =
                std::clamp<int32_t>(static_cast<int32_t>(std::lround(smooth_bars_[i])), 10, kMaxBarH);
            lv_obj_set_size(bars_[i], 6, h);
            lv_obj_set_y(bars_[i], kBaseBottomY - h);
        }
    }

    static void MuteClickCb(lv_event_t* e) {
        auto* self = static_cast<AnimePopView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->RequestMuteToggle();
    }

    static void CharTapCb(lv_event_t* e) {
        auto* self = static_cast<AnimePopView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->Persona().TriggerBodyPoke(self->host_->CurrentNowMs());
        self->hop_vel_ = -7.0f;
        self->fx_ticks_ = 20;
        if (self->fx_img_ != nullptr) {
            self->fx_icon_.LoadPng(self->host_, "ic_sparkle.png", self->fx_img_);
            lv_obj_set_pos(self->fx_img_, 228, 46);
            lv_obj_set_style_opa(self->fx_img_, LV_OPA_COVER, 0);
            lv_obj_remove_flag(self->fx_img_, LV_OBJ_FLAG_HIDDEN);
        }
    }

    static void TapActionCb(lv_event_t* e) {
        auto* self = static_cast<AnimePopView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->RequestActionTap();
    }

    PhaseBViewHost* host_ = nullptr;
    lv_obj_t* root_ = nullptr;
    lv_obj_t* bg_img_ = nullptr;
    lv_obj_t* top_scrim_ = nullptr;
    lv_obj_t* char_group_ = nullptr;
    lv_obj_t* pose_img_ = nullptr;
    lv_obj_t* diff_img_ = nullptr;
    lv_obj_t* fx_img_ = nullptr;
    lv_obj_t* left_chip_ = nullptr;
    lv_obj_t* link_dot_ = nullptr;
    lv_obj_t* clock_label_ = nullptr;
    lv_obj_t* wx_icon_img_ = nullptr;
    lv_obj_t* wx_temp_label_ = nullptr;
    lv_obj_t* right_row_ = nullptr;
    lv_obj_t* mute_btn_ = nullptr;
    lv_obj_t* mute_icon_img_ = nullptr;
    lv_obj_t* mute_label_ = nullptr;
    lv_obj_t* bat_chip_ = nullptr;
    lv_obj_t* bat_shell_ = nullptr;
    lv_obj_t* bat_fill_ = nullptr;
    lv_obj_t* bat_label_ = nullptr;
    lv_obj_t* dock_ = nullptr;
    lv_obj_t* music_icon_img_ = nullptr;
    lv_obj_t* dock_label_ = nullptr;
    lv_obj_t* bars_[6] = {};
    std::array<float, 6> smooth_bars_{};

    ManagedRgb565Background bg_asset_;
    ManagedRgb565A8Sprite pose_sprite_;
    ManagedRgb565A8SpriteCache<4> diff_cache_;
    ManagedRgb565A8Sprite mic_icon_;
    ManagedRgb565A8Sprite music_icon_;
    ManagedRgb565A8Sprite wx_icon_;
    ManagedRgb565A8Sprite fx_icon_;
    float bounce_phase_ = 0.0f;
    float hop_y_ = 0.0f;
    float hop_vel_ = 0.0f;
    int32_t fx_ticks_ = 0;
};

}  // namespace

std::unique_ptr<PhaseBView> CreateAnimePopView() {
    return std::make_unique<AnimePopView>();
}

}  // namespace hm
