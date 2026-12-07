// SPDX-License-Identifier: AGPL-3.0-only
// Screen 1 (Boot Default): XiaoRui-chan Gentle Theater v3.
// Frameless editorial clock + date/weather stack, clean single mute pill, refined gold-accent
// Galgame dialogue card, vector icons (zero emoji), and full-body spring-bounce interaction.

#include "phase_b_view.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace hm {

namespace {

const char* PoseFilenameS1(XiaoRuiPose pose) {
    switch (pose) {
        case XiaoRuiPose::kSpeak:
            return "s1_pose_speak.png";
        case XiaoRuiPose::kMusicThink:
            return "s1_pose_music_think.png";
        case XiaoRuiPose::kSleep:
            return "s1_pose_sleep.png";
        case XiaoRuiPose::kIdle:
        default:
            return "s1_pose_idle.png";
    }
}

const char* DiffFilenameS1(XiaoRuiDiffExpression diff) {
    switch (diff) {
        case XiaoRuiDiffExpression::kBlink:
            return "s1_diff_blink.png";
        case XiaoRuiDiffExpression::kListen:
            return "s1_diff_listen.png";
        case XiaoRuiDiffExpression::kMouthMid:
            return "s1_diff_mouth_mid.png";
        case XiaoRuiDiffExpression::kMouthWide:
            return "s1_diff_mouth_wide.png";
        case XiaoRuiDiffExpression::kBlush:
            return "s1_diff_blush.png";
        case XiaoRuiDiffExpression::kDizzy:
            return "s1_diff_dizzy.png";
        case XiaoRuiDiffExpression::kWink:
            return "s1_diff_wink.png";
        case XiaoRuiDiffExpression::kNone:
        default:
            return nullptr;
    }
}

uint32_t HaloColorForState(XiaoRuiVoiceState state) {
    switch (state) {
        case XiaoRuiVoiceState::kListening:
        case XiaoRuiVoiceState::kWake:
            return 0x38BDF8;
        case XiaoRuiVoiceState::kThinking:
        case XiaoRuiVoiceState::kMusic:
            return 0xC084FC;
        case XiaoRuiVoiceState::kSpeaking:
            return 0xFB7185;
        case XiaoRuiVoiceState::kMuted:
            return 0x94A3B8;
        case XiaoRuiVoiceState::kError:
            return 0xF87171;
        case XiaoRuiVoiceState::kIdle:
        default:
            return 0xFCD34D;
    }
}

const char* StateLabelZh(XiaoRuiVoiceState state) {
    switch (state) {
        case XiaoRuiVoiceState::kListening:
        case XiaoRuiVoiceState::kWake:
            return "在听";
        case XiaoRuiVoiceState::kThinking:
            return "思考";
        case XiaoRuiVoiceState::kSpeaking:
            return "在说";
        case XiaoRuiVoiceState::kMusic:
            return "听歌";
        case XiaoRuiVoiceState::kMuted:
            return "静音";
        case XiaoRuiVoiceState::kError:
            return "异常";
        case XiaoRuiVoiceState::kIdle:
        default:
            return "待机";
    }
}

const char* WeekdayShortZh(int wday) {
    static const char* const kDays[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
    return (wday >= 0 && wday <= 6) ? kDays[wday] : "";
}

class AnimeTheaterView final : public PhaseBView {
public:
    void OnShow(lv_obj_t* parent, PhaseBViewHost* host, const PhaseBStateSnapshot& snap) override {
        host_ = host;
        root_ = parent;
        const lv_font_t* font = host_->ActiveFont();

        // 1. Warm window background (480x320)
        bg_img_ = lv_image_create(root_);
        lv_obj_set_pos(bg_img_, 0, 0);
        lv_obj_set_size(bg_img_, LV_HOR_RES, LV_VER_RES);
        lv_obj_remove_flag(bg_img_, LV_OBJ_FLAG_CLICKABLE);
        bg_asset_.LoadJpeg(host_, "s1_bg.jpg", bg_img_);

        // Subtle left-to-right readability scrim (keeps window warm while giving left text high contrast)
        scrim_ = lv_obj_create(root_);
        lv_obj_set_pos(scrim_, 0, 0);
        lv_obj_set_size(scrim_, 276, LV_VER_RES);
        lv_obj_set_style_radius(scrim_, 0, 0);
        lv_obj_set_style_border_width(scrim_, 0, 0);
        lv_obj_set_style_pad_all(scrim_, 0, 0);
        lv_obj_set_style_bg_color(scrim_, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_bg_grad_color(scrim_, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_bg_grad_dir(scrim_, LV_GRAD_DIR_HOR, 0);
        lv_obj_set_style_bg_opa(scrim_, LV_OPA_60, 0);
        lv_obj_set_style_bg_grad_opa(scrim_, LV_OPA_TRANSP, 0);
        lv_obj_remove_flag(scrim_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(scrim_, LV_OBJ_FLAG_CLICKABLE);

        // 2. Soft state-reactive halo aura behind XiaoRui's head
        halo_ring_ = lv_obj_create(root_);
        lv_obj_set_pos(halo_ring_, 286, 48);
        lv_obj_set_size(halo_ring_, 152, 152);
        lv_obj_set_style_radius(halo_ring_, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(halo_ring_, lv_color_hex(0xFCD34D), 0);
        lv_obj_set_style_bg_opa(halo_ring_, LV_OPA_20, 0);
        lv_obj_set_style_border_width(halo_ring_, 2, 0);
        lv_obj_set_style_border_color(halo_ring_, lv_color_hex(0xFEF08A), 0);
        lv_obj_set_style_border_opa(halo_ring_, LV_OPA_50, 0);
        lv_obj_remove_flag(halo_ring_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(halo_ring_, LV_OBJ_FLAG_CLICKABLE);

        // 3. Right-aligned character group (220x276) with pose + aligned face diff
        char_group_ = lv_obj_create(root_);
        lv_obj_set_pos(char_group_, 252, 44);
        lv_obj_set_size(char_group_, ui_assets::kS1PoseWidth, ui_assets::kS1PoseHeight);
        lv_obj_set_style_bg_opa(char_group_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(char_group_, 0, 0);
        lv_obj_set_style_pad_all(char_group_, 0, 0);
        lv_obj_remove_flag(char_group_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(char_group_, LV_OBJ_FLAG_CLICKABLE);

        pose_img_ = lv_image_create(char_group_);
        lv_obj_set_pos(pose_img_, 0, 0);
        lv_obj_remove_flag(pose_img_, LV_OBJ_FLAG_CLICKABLE);

        diff_img_ = lv_image_create(char_group_);
        lv_obj_set_pos(diff_img_, ui_assets::kS1DiffOffsetX, ui_assets::kS1DiffOffsetY);
        lv_obj_remove_flag(diff_img_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(diff_img_, LV_OBJ_FLAG_HIDDEN);

        // Floating reaction burst icon (heart on head-pat, sparkle on body-poke)
        fx_img_ = lv_image_create(root_);
        lv_obj_set_pos(fx_img_, 346, 46);
        lv_obj_remove_flag(fx_img_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(fx_img_, LV_OBJ_FLAG_HIDDEN);

        // Full-body interactive hotzones (head pat top, playful body poke bottom)
        pat_zone_ = lv_obj_create(root_);
        lv_obj_set_pos(pat_zone_, 272, 36);
        lv_obj_set_size(pat_zone_, 192, 118);
        lv_obj_set_style_bg_opa(pat_zone_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(pat_zone_, 0, 0);
        lv_obj_remove_flag(pat_zone_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(pat_zone_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(pat_zone_, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(pat_zone_, HeadPatClickCb, LV_EVENT_CLICKED, this);

        body_zone_ = lv_obj_create(root_);
        lv_obj_set_pos(body_zone_, 272, 154);
        lv_obj_set_size(body_zone_, 192, 140);
        lv_obj_set_style_bg_opa(body_zone_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(body_zone_, 0, 0);
        lv_obj_remove_flag(body_zone_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(body_zone_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(body_zone_, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(body_zone_, BodyPokeClickCb, LV_EVENT_CLICKED, this);

        // 4. Layer 1 (Top-Left): Frameless micro status + Hero Clock + Date/Weather stack
        link_dot_ = lv_obj_create(root_);
        lv_obj_set_pos(link_dot_, 18, 20);
        lv_obj_set_size(link_dot_, 8, 8);
        lv_obj_set_style_radius(link_dot_, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(link_dot_, 0, 0);
        lv_obj_remove_flag(link_dot_, LV_OBJ_FLAG_CLICKABLE);

        link_label_ = lv_label_create(root_);
        lv_obj_set_pos(link_label_, 30, 14);
        lv_obj_set_style_text_font(link_label_, font, 0);
        lv_obj_set_style_text_color(link_label_, lv_color_hex(0xFFFBEB), 0);
        lv_label_set_text(link_label_, "离线");

        // Clean geometric vector battery indicator (frame + dynamic fill + nub)
        bat_group_ = lv_obj_create(root_);
        lv_obj_set_pos(bat_group_, 86, 15);
        lv_obj_set_size(bat_group_, 90, 18);
        lv_obj_set_style_bg_opa(bat_group_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(bat_group_, 0, 0);
        lv_obj_set_style_pad_all(bat_group_, 0, 0);
        lv_obj_remove_flag(bat_group_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(bat_group_, LV_OBJ_FLAG_CLICKABLE);

        bat_shell_ = lv_obj_create(bat_group_);
        lv_obj_set_pos(bat_shell_, 0, 3);
        lv_obj_set_size(bat_shell_, 18, 11);
        lv_obj_set_style_radius(bat_shell_, 2, 0);
        lv_obj_set_style_bg_opa(bat_shell_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(bat_shell_, 1, 0);
        lv_obj_set_style_border_color(bat_shell_, lv_color_hex(0xA7F3D0), 0);
        lv_obj_set_style_pad_all(bat_shell_, 0, 0);
        lv_obj_remove_flag(bat_shell_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(bat_shell_, LV_OBJ_FLAG_CLICKABLE);

        bat_fill_ = lv_obj_create(bat_shell_);
        lv_obj_set_pos(bat_fill_, 2, 2);
        lv_obj_set_size(bat_fill_, 10, 5);
        lv_obj_set_style_radius(bat_fill_, 1, 0);
        lv_obj_set_style_bg_color(bat_fill_, lv_color_hex(0x34D399), 0);
        lv_obj_set_style_bg_opa(bat_fill_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(bat_fill_, 0, 0);
        lv_obj_remove_flag(bat_fill_, LV_OBJ_FLAG_CLICKABLE);

        bat_nub_ = lv_obj_create(bat_group_);
        lv_obj_set_pos(bat_nub_, 19, 6);
        lv_obj_set_size(bat_nub_, 2, 5);
        lv_obj_set_style_radius(bat_nub_, 1, 0);
        lv_obj_set_style_bg_color(bat_nub_, lv_color_hex(0xA7F3D0), 0);
        lv_obj_set_style_bg_opa(bat_nub_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(bat_nub_, 0, 0);
        lv_obj_remove_flag(bat_nub_, LV_OBJ_FLAG_CLICKABLE);

        bat_label_ = lv_label_create(bat_group_);
        lv_obj_set_pos(bat_label_, 25, 1);
        lv_obj_set_style_text_font(bat_label_, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(bat_label_, lv_color_hex(0xA7F3D0), 0);
        lv_label_set_text(bat_label_, "");

        // Frameless Hero Clock (48px)
        time_label_ = lv_label_create(root_);
        lv_obj_set_pos(time_label_, 14, 42);
        lv_obj_set_style_text_font(time_label_, &lv_font_montserrat_48, 0);
        lv_obj_set_style_text_color(time_label_, lv_color_hex(0xFFFBEB), 0);
        lv_label_set_text(time_label_, "--:--");

        // Clock right stack: Date (top) + Weather icon & temp (bottom)
        date_label_ = lv_label_create(root_);
        lv_obj_set_pos(date_label_, 156, 46);
        lv_obj_set_width(date_label_, 98);
        lv_obj_set_style_text_font(date_label_, font, 0);
        lv_obj_set_style_text_color(date_label_, lv_color_hex(0xFEF3C7), 0);
        lv_obj_set_style_text_opa(date_label_, LV_OPA_80, 0);
        lv_label_set_text(date_label_, "");

        wx_row_ = lv_obj_create(root_);
        lv_obj_set_pos(wx_row_, 154, 68);
        lv_obj_set_size(wx_row_, 96, 24);
        lv_obj_set_style_bg_opa(wx_row_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(wx_row_, 0, 0);
        lv_obj_set_style_pad_all(wx_row_, 0, 0);
        lv_obj_remove_flag(wx_row_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(wx_row_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(wx_row_, LV_OBJ_FLAG_HIDDEN);

        wx_icon_img_ = lv_image_create(wx_row_);
        lv_obj_set_pos(wx_icon_img_, 0, 2);
        lv_obj_remove_flag(wx_icon_img_, LV_OBJ_FLAG_CLICKABLE);

        wx_temp_label_ = lv_label_create(wx_row_);
        lv_obj_set_pos(wx_temp_label_, 24, 3);
        lv_obj_set_style_text_font(wx_temp_label_, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(wx_temp_label_, lv_color_hex(0xFFFBEB), 0);
        lv_label_set_text(wx_temp_label_, "");

        // 5. Layer 2 (Middle-Left): Single clean tactile Mute Toggle Pill with generous breathing room
        mute_btn_ = lv_obj_create(root_);
        lv_obj_set_pos(mute_btn_, 16, 112);
        lv_obj_set_size(mute_btn_, 126, 38);
        lv_obj_set_ext_click_area(mute_btn_, 8);
        lv_obj_set_style_radius(mute_btn_, 19, 0);
        lv_obj_set_style_bg_color(mute_btn_, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_bg_opa(mute_btn_, LV_OPA_70, 0);
        lv_obj_set_style_border_width(mute_btn_, 1, 0);
        lv_obj_set_style_border_color(mute_btn_, lv_color_hex(0x34D399), 0);
        lv_obj_set_style_pad_all(mute_btn_, 0, 0);
        lv_obj_remove_flag(mute_btn_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(mute_btn_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(mute_btn_, MuteClickCb, LV_EVENT_CLICKED, this);

        mute_icon_img_ = lv_image_create(mute_btn_);
        lv_obj_set_pos(mute_icon_img_, 12, 9);
        lv_obj_remove_flag(mute_icon_img_, LV_OBJ_FLAG_CLICKABLE);

        mute_label_ = lv_label_create(mute_btn_);
        lv_obj_set_pos(mute_label_, 36, 9);
        lv_obj_set_style_text_font(mute_label_, font, 0);
        lv_obj_set_style_text_color(mute_label_, lv_color_hex(0xECFDF5), 0);
        lv_label_set_text(mute_label_, "麦克风 开");

        // 6. Layer 3 (Bottom-Left): Single refined frosted Galgame dialogue card with warm gold bar
        dialog_box_ = lv_obj_create(root_);
        lv_obj_set_pos(dialog_box_, 16, 194);
        lv_obj_set_size(dialog_box_, 234, 86);
        lv_obj_set_style_radius(dialog_box_, 14, 0);
        lv_obj_set_style_bg_color(dialog_box_, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_bg_opa(dialog_box_, LV_OPA_80, 0);
        lv_obj_set_style_border_width(dialog_box_, 1, 0);
        lv_obj_set_style_border_color(dialog_box_, lv_color_hex(0xFDE68A), 0);
        lv_obj_set_style_border_opa(dialog_box_, LV_OPA_40, 0);
        lv_obj_set_style_pad_all(dialog_box_, 0, 0);
        lv_obj_remove_flag(dialog_box_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(dialog_box_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(dialog_box_, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(dialog_box_, DialogTapCb, LV_EVENT_CLICKED, this);

        dialog_accent_ = lv_obj_create(dialog_box_);
        lv_obj_set_pos(dialog_accent_, 0, 10);
        lv_obj_set_size(dialog_accent_, 3, 64);
        lv_obj_set_style_radius(dialog_accent_, 2, 0);
        lv_obj_set_style_bg_color(dialog_accent_, lv_color_hex(0xFCD34D), 0);
        lv_obj_set_style_bg_opa(dialog_accent_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(dialog_accent_, 0, 0);
        lv_obj_remove_flag(dialog_accent_, LV_OBJ_FLAG_CLICKABLE);

        wave_icon_img_ = lv_image_create(dialog_box_);
        lv_obj_set_pos(wave_icon_img_, 12, 8);
        lv_obj_remove_flag(wave_icon_img_, LV_OBJ_FLAG_CLICKABLE);
        wave_icon_.LoadPng(host_, "ic_wave.png", wave_icon_img_);

        state_pill_ = lv_label_create(dialog_box_);
        lv_obj_set_pos(state_pill_, 32, 7);
        lv_obj_set_width(state_pill_, 190);
        lv_obj_set_style_text_font(state_pill_, font, 0);
        lv_obj_set_style_text_color(state_pill_, lv_color_hex(0xFDE68A), 0);
        lv_label_set_text(state_pill_, "小瑞娘 · 待机");

        dialog_label_ = lv_label_create(dialog_box_);
        lv_obj_set_pos(dialog_label_, 12, 32);
        lv_obj_set_size(dialog_label_, 212, 46);
        lv_label_set_long_mode(dialog_label_, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(dialog_label_, font, 0);
        lv_obj_set_style_text_color(dialog_label_, lv_color_hex(0xFFFBEB), 0);
        lv_label_set_text(dialog_label_, "轻唤我即可对话，摸摸头或点我都有互动哦～");

        UpdateCharacterLocked(snap);
        UpdateStatusLocked(snap);
        UpdateDialogLocked(snap);
    }

    void OnHide() override {
        diff_cache_.UnloadAll(true);
        pose_sprite_.Unload(true);
        bg_asset_.Unload(true);
        mic_icon_.Unload(true);
        wave_icon_.Unload(true);
        wx_icon_.Unload(true);
        fx_icon_.Unload(true);
        root_ = nullptr;
        bg_img_ = nullptr;
        scrim_ = nullptr;
        halo_ring_ = nullptr;
        char_group_ = nullptr;
        pose_img_ = nullptr;
        diff_img_ = nullptr;
        fx_img_ = nullptr;
        pat_zone_ = nullptr;
        body_zone_ = nullptr;
        link_dot_ = nullptr;
        link_label_ = nullptr;
        bat_group_ = nullptr;
        bat_shell_ = nullptr;
        bat_fill_ = nullptr;
        bat_nub_ = nullptr;
        bat_label_ = nullptr;
        time_label_ = nullptr;
        date_label_ = nullptr;
        wx_row_ = nullptr;
        wx_icon_img_ = nullptr;
        wx_temp_label_ = nullptr;
        mute_btn_ = nullptr;
        mute_icon_img_ = nullptr;
        mute_label_ = nullptr;
        dialog_box_ = nullptr;
        dialog_accent_ = nullptr;
        wave_icon_img_ = nullptr;
        state_pill_ = nullptr;
        dialog_label_ = nullptr;
    }

    void OnFastTick(const PhaseBStateSnapshot& snap) override {
        UpdateCharacterLocked(snap);
        UpdateDialogLocked(snap);
    }

    void OnSlowTick(const PhaseBStateSnapshot& snap) override {
        UpdateStatusLocked(snap);
    }

    void OnStateChanged(const PhaseBStateSnapshot& snap) override {
        UpdateCharacterLocked(snap);
        UpdateStatusLocked(snap);
        UpdateDialogLocked(snap);
    }

    void OnFontChanged(const lv_font_t* font) override {
        if (link_label_) lv_obj_set_style_text_font(link_label_, font, 0);
        if (date_label_) lv_obj_set_style_text_font(date_label_, font, 0);
        if (mute_label_) lv_obj_set_style_text_font(mute_label_, font, 0);
        if (state_pill_) lv_obj_set_style_text_font(state_pill_, font, 0);
        if (dialog_label_) lv_obj_set_style_text_font(dialog_label_, font, 0);
    }

private:
    void TriggerSpringHop(float impulse, const char* fx_filename, int32_t fx_y) {
        hop_vel_ = impulse;
        fx_ticks_ = 22;  // ~720 ms floating burst
        fx_base_y_ = fx_y;
        if (fx_img_ != nullptr && host_ != nullptr && fx_filename != nullptr) {
            fx_icon_.LoadPng(host_, fx_filename, fx_img_);
            lv_obj_set_pos(fx_img_, 350, fx_base_y_);
            lv_obj_set_style_opa(fx_img_, LV_OPA_COVER, 0);
            lv_obj_remove_flag(fx_img_, LV_OBJ_FLAG_HIDDEN);
        }
    }

    void UpdateCharacterLocked(const PhaseBStateSnapshot& snap) {
        if (host_ == nullptr || pose_img_ == nullptr || diff_img_ == nullptr) {
            return;
        }
        auto& persona = host_->Persona();
        const XiaoRuiPose pose = persona.current_pose(snap.now_ms);
        const XiaoRuiDiffExpression diff = persona.current_diff(snap.now_ms);

        pose_sprite_.LoadPng(host_, PoseFilenameS1(pose), pose_img_);
        const char* diff_file = DiffFilenameS1(diff);
        if (diff_file != nullptr) {
            diff_cache_.ShowPng(host_, diff_file, diff_img_);
        } else {
            diff_cache_.HideOnly();
        }

        // Gentle breathing float + spring-damped tap hop physics
        phase_ += 0.085f;
        if (phase_ > 6.2831853f) phase_ -= 6.2831853f;
        hop_vel_ += (-0.34f * hop_y_);
        hop_vel_ *= 0.72f;
        hop_y_ += hop_vel_;
        if (std::fabs(hop_y_) < 0.15f && std::fabs(hop_vel_) < 0.15f) {
            hop_y_ = 0.0f;
            hop_vel_ = 0.0f;
        }
        const int32_t breath_y = static_cast<int32_t>(std::lround(std::sin(phase_) * 3.0f));
        const int32_t total_y = 44 + breath_y + static_cast<int32_t>(std::lround(hop_y_));
        if (char_group_ != nullptr) {
            lv_obj_set_y(char_group_, std::clamp<int32_t>(total_y, 26, 52));
        }

        if (fx_img_ != nullptr && fx_ticks_ > 0) {
            --fx_ticks_;
            const int32_t rise = (22 - fx_ticks_) * 1;
            lv_obj_set_y(fx_img_, fx_base_y_ - rise);
            lv_obj_set_style_opa(fx_img_, static_cast<lv_opa_t>((fx_ticks_ * 255) / 22), 0);
            if (fx_ticks_ == 0) {
                lv_obj_add_flag(fx_img_, LV_OBJ_FLAG_HIDDEN);
            }
        }

        if (halo_ring_ != nullptr) {
            const uint32_t halo_col = HaloColorForState(persona.effective_voice_state());
            lv_obj_set_style_bg_color(halo_ring_, lv_color_hex(halo_col), 0);
            lv_obj_set_style_border_color(halo_ring_, lv_color_hex(halo_col), 0);
            const lv_opa_t opa = static_cast<lv_opa_t>(
                45 + static_cast<int>((std::sin(phase_) + 1.0f) * 20.0f));
            lv_obj_set_style_bg_opa(halo_ring_, opa, 0);
            lv_obj_set_y(halo_ring_, 48 + (breath_y / 2) + static_cast<int32_t>(std::lround(hop_y_ * 0.5f)));
        }
    }

    void UpdateStatusLocked(const PhaseBStateSnapshot& snap) {
        if (time_label_ == nullptr || host_ == nullptr) return;
        const time_t now = std::time(nullptr);
        struct tm tm_buf = {};
        localtime_r(&now, &tm_buf);
        if (tm_buf.tm_year + 1900 >= 2024) {
            char tb[8], db[24];
            std::strftime(tb, sizeof(tb), "%H:%M", &tm_buf);
            std::snprintf(db, sizeof(db), "%02d/%02d %s", tm_buf.tm_mon + 1, tm_buf.tm_mday,
                          WeekdayShortZh(tm_buf.tm_wday));
            lv_label_set_text(time_label_, tb);
            lv_label_set_text(date_label_, db);
        } else {
            lv_label_set_text(time_label_, "--:--");
            lv_label_set_text(date_label_, "");
        }

        const uint32_t dot_col = ServerLinkDotColor(snap.link_visual);
        lv_obj_set_style_bg_color(link_dot_, lv_color_hex(dot_col), 0);
        lv_label_set_text(link_label_, ServerLinkText(snap.link_visual));

        if (bat_group_ != nullptr) {
            if (snap.telemetry.has_battery) {
                lv_obj_remove_flag(bat_group_, LV_OBJ_FLAG_HIDDEN);
                const uint8_t pct = std::min<uint8_t>(snap.telemetry.battery_pct, 100);
                const int32_t fill_w = std::max<int32_t>(2, (static_cast<int32_t>(pct) * 12) / 100);
                const uint32_t fill_col =
                    (pct <= 20) ? 0xFB7185 : (snap.telemetry.charging ? 0xFCD34D : 0x34D399);
                lv_obj_set_width(bat_fill_, fill_w);
                lv_obj_set_style_bg_color(bat_fill_, lv_color_hex(fill_col), 0);
                char bat[16];
                std::snprintf(bat, sizeof(bat), "%u%%%s", static_cast<unsigned>(pct),
                              snap.telemetry.charging ? "+" : "");
                lv_label_set_text(bat_label_, bat);
            } else {
                lv_obj_add_flag(bat_group_, LV_OBJ_FLAG_HIDDEN);
            }
        }

        if (wx_row_ != nullptr && wx_icon_img_ != nullptr && wx_temp_label_ != nullptr) {
            if (snap.weather.valid) {
                wx_icon_.LoadPng(host_, WeatherIconFilename(snap.weather.kind), wx_icon_img_);
                char wbuf[16];
                std::snprintf(wbuf, sizeof(wbuf), "%d°C", static_cast<int>(snap.weather.temp_c));
                lv_label_set_text(wx_temp_label_, wbuf);
                lv_obj_remove_flag(wx_row_, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(wx_row_, LV_OBJ_FLAG_HIDDEN);
            }
        }

        if (mute_btn_ != nullptr && mute_icon_img_ != nullptr && mute_label_ != nullptr) {
            mic_icon_.LoadPng(host_, snap.muted ? "ic_mic_off.png" : "ic_mic_on.png", mute_icon_img_);
            lv_label_set_text(mute_label_, snap.muted ? "已静音" : "麦克风 开");
            lv_obj_set_style_bg_color(mute_btn_, lv_color_hex(snap.muted ? 0x7F1D1D : 0x0F172A), 0);
            lv_obj_set_style_border_color(mute_btn_,
                                          lv_color_hex(snap.muted ? 0xFB7185 : 0x34D399), 0);
            lv_obj_set_style_text_color(mute_label_,
                                        lv_color_hex(snap.muted ? 0xFFE4E6 : 0xECFDF5), 0);
        }

        const XiaoRuiVoiceState vs = host_->Persona().effective_voice_state();
        char st_buf[48];
        std::snprintf(st_buf, sizeof(st_buf), "小瑞娘 · %s", StateLabelZh(vs));
        lv_label_set_text(state_pill_, st_buf);
    }

    void UpdateDialogLocked(const PhaseBStateSnapshot& snap) {
        if (dialog_label_ == nullptr || host_ == nullptr) return;
        const auto& persona = host_->Persona();
        if (snap.subtitle_active && !snap.subtitle_visible.empty()) {
            lv_label_set_text(dialog_label_, snap.subtitle_visible.c_str());
        } else if (persona.is_dizzy(snap.now_ms)) {
            lv_label_set_text(dialog_label_, "呜哇——天旋地转的，别摇啦～");
        } else if (persona.is_blushing(snap.now_ms)) {
            lv_label_set_text(dialog_label_, "唔…突然摸头会害羞的啦！");
        } else if (persona.is_poked(snap.now_ms)) {
            lv_label_set_text(dialog_label_, "呀～别戳啦，有什么事吩咐小瑞？");
        } else if (persona.is_winking(snap.now_ms)) {
            lv_label_set_text(dialog_label_, "咔嚓！让我看清楚啦～");
        } else if (snap.muted) {
            lv_label_set_text(dialog_label_, "麦克风已静音，点上方按钮随时恢复收音。");
        } else {
            lv_label_set_text(dialog_label_, "轻唤我即可对话，摸摸头或点我都有互动哦～");
        }
    }

    static void MuteClickCb(lv_event_t* e) {
        auto* self = static_cast<AnimeTheaterView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->RequestMuteToggle();
    }

    static void HeadPatClickCb(lv_event_t* e) {
        auto* self = static_cast<AnimeTheaterView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->Persona().TriggerHeadPat(self->host_->CurrentNowMs());
        self->TriggerSpringHop(-7.5f, "ic_heart.png", 52);
    }

    static void BodyPokeClickCb(lv_event_t* e) {
        auto* self = static_cast<AnimeTheaterView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->Persona().TriggerBodyPoke(self->host_->CurrentNowMs());
        self->TriggerSpringHop(-5.5f, "ic_sparkle.png", 148);
    }

    static void DialogTapCb(lv_event_t* e) {
        auto* self = static_cast<AnimeTheaterView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->RequestActionTap();
    }

    PhaseBViewHost* host_ = nullptr;
    lv_obj_t* root_ = nullptr;
    lv_obj_t* bg_img_ = nullptr;
    lv_obj_t* scrim_ = nullptr;
    lv_obj_t* halo_ring_ = nullptr;
    lv_obj_t* char_group_ = nullptr;
    lv_obj_t* pose_img_ = nullptr;
    lv_obj_t* diff_img_ = nullptr;
    lv_obj_t* fx_img_ = nullptr;
    lv_obj_t* pat_zone_ = nullptr;
    lv_obj_t* body_zone_ = nullptr;
    lv_obj_t* link_dot_ = nullptr;
    lv_obj_t* link_label_ = nullptr;
    lv_obj_t* bat_group_ = nullptr;
    lv_obj_t* bat_shell_ = nullptr;
    lv_obj_t* bat_fill_ = nullptr;
    lv_obj_t* bat_nub_ = nullptr;
    lv_obj_t* bat_label_ = nullptr;
    lv_obj_t* time_label_ = nullptr;
    lv_obj_t* date_label_ = nullptr;
    lv_obj_t* wx_row_ = nullptr;
    lv_obj_t* wx_icon_img_ = nullptr;
    lv_obj_t* wx_temp_label_ = nullptr;
    lv_obj_t* mute_btn_ = nullptr;
    lv_obj_t* mute_icon_img_ = nullptr;
    lv_obj_t* mute_label_ = nullptr;
    lv_obj_t* dialog_box_ = nullptr;
    lv_obj_t* dialog_accent_ = nullptr;
    lv_obj_t* wave_icon_img_ = nullptr;
    lv_obj_t* state_pill_ = nullptr;
    lv_obj_t* dialog_label_ = nullptr;

    ManagedRgb565Background bg_asset_;
    ManagedRgb565A8Sprite pose_sprite_;
    ManagedRgb565A8SpriteCache<4> diff_cache_;
    ManagedRgb565A8Sprite mic_icon_;
    ManagedRgb565A8Sprite wave_icon_;
    ManagedRgb565A8Sprite wx_icon_;
    ManagedRgb565A8Sprite fx_icon_;
    float phase_ = 0.0f;
    float hop_y_ = 0.0f;
    float hop_vel_ = 0.0f;
    int32_t fx_ticks_ = 0;
    int32_t fx_base_y_ = 52;
};

}  // namespace

std::unique_ptr<PhaseBView> CreateAnimeTheaterView() {
    return std::make_unique<AnimeTheaterView>();
}

}  // namespace hm
