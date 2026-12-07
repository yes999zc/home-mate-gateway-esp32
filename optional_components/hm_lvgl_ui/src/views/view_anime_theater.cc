// SPDX-License-Identifier: AGPL-3.0-only
// Screen 1 (Boot Default): XiaoRui-chan Gentle Theater (Galgame bust + warm window backdrop +
// frosted time/battery/link capsule + typewriter dialogue box + head-pat blush & shake dizzy).

#include "phase_b_view.h"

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
            return 0x38BDF8;  // Sky cyan
        case XiaoRuiVoiceState::kThinking:
        case XiaoRuiVoiceState::kMusic:
            return 0xC084FC;  // Soft lavender
        case XiaoRuiVoiceState::kSpeaking:
            return 0xFB7185;  // Warm coral
        case XiaoRuiVoiceState::kMuted:
            return 0x94A3B8;  // Muted slate
        case XiaoRuiVoiceState::kError:
            return 0xF87171;  // Alert red
        case XiaoRuiVoiceState::kIdle:
        default:
            return 0xFCD34D;  // Golden halo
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

const char* BatterySymbol(uint8_t pct) {
    if (pct >= 85) return LV_SYMBOL_BATTERY_FULL;
    if (pct >= 60) return LV_SYMBOL_BATTERY_3;
    if (pct >= 35) return LV_SYMBOL_BATTERY_2;
    if (pct >= 15) return LV_SYMBOL_BATTERY_1;
    return LV_SYMBOL_BATTERY_EMPTY;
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

        // 2. Soft state-reactive halo aura behind XiaoRui's head/crown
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

        // Head-pat interactive hotzone over XiaoRui's head & cat ears
        pat_zone_ = lv_obj_create(root_);
        lv_obj_set_pos(pat_zone_, 292, 40);
        lv_obj_set_size(pat_zone_, 140, 96);
        lv_obj_set_style_bg_opa(pat_zone_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(pat_zone_, 0, 0);
        lv_obj_remove_flag(pat_zone_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(pat_zone_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(pat_zone_, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(pat_zone_, HeadPatClickCb, LV_EVENT_CLICKED, this);

        // 4. Top-left frosted glass capsule (Time / Online / Battery+Charging / Voice State)
        capsule_ = lv_obj_create(root_);
        lv_obj_set_pos(capsule_, 12, 12);
        lv_obj_set_size(capsule_, 240, 70);
        lv_obj_set_style_radius(capsule_, 16, 0);
        lv_obj_set_style_bg_color(capsule_, lv_color_hex(0x1E293B), 0);
        lv_obj_set_style_bg_opa(capsule_, LV_OPA_70, 0);
        lv_obj_set_style_border_width(capsule_, 1, 0);
        lv_obj_set_style_border_color(capsule_, lv_color_hex(0xFDE68A), 0);
        lv_obj_set_style_border_opa(capsule_, LV_OPA_40, 0);
        lv_obj_set_style_pad_all(capsule_, 0, 0);
        lv_obj_remove_flag(capsule_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(capsule_, LV_OBJ_FLAG_CLICKABLE);

        time_label_ = lv_label_create(capsule_);
        lv_obj_set_pos(time_label_, 10, 6);
        lv_obj_set_style_text_font(time_label_, &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_color(time_label_, lv_color_hex(0xFFFBEB), 0);
        lv_label_set_text(time_label_, "--:--");

        link_dot_ = lv_obj_create(capsule_);
        lv_obj_set_pos(link_dot_, 104, 16);
        lv_obj_set_size(link_dot_, 8, 8);
        lv_obj_set_style_radius(link_dot_, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(link_dot_, 0, 0);
        lv_obj_remove_flag(link_dot_, LV_OBJ_FLAG_CLICKABLE);

        link_label_ = lv_label_create(capsule_);
        lv_obj_set_pos(link_label_, 116, 10);
        lv_obj_set_width(link_label_, 58);
        lv_label_set_long_mode(link_label_, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_font(link_label_, font, 0);
        lv_obj_set_style_text_color(link_label_, lv_color_hex(0xE2E8F0), 0);
        lv_label_set_text(link_label_, "离线");

        bat_label_ = lv_label_create(capsule_);
        lv_obj_set_pos(bat_label_, 174, 13);
        lv_obj_set_width(bat_label_, 58);
        lv_label_set_long_mode(bat_label_, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_align(bat_label_, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_font(bat_label_, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(bat_label_, lv_color_hex(0xA7F3D0), 0);
        lv_label_set_text(bat_label_, "");

        state_pill_ = lv_label_create(capsule_);
        lv_obj_set_pos(state_pill_, 12, 42);
        lv_obj_set_width(state_pill_, 212);
        lv_obj_set_style_text_font(state_pill_, font, 0);
        lv_obj_set_style_text_color(state_pill_, lv_color_hex(0xFDE68A), 0);
        lv_label_set_text(state_pill_, "小瑞娘 · 待机");

        // 5. Bottom-left Galgame frosted typewriter dialogue box
        dialog_box_ = lv_obj_create(root_);
        lv_obj_set_pos(dialog_box_, 12, 204);
        lv_obj_set_size(dialog_box_, 244, 84);
        lv_obj_set_style_radius(dialog_box_, 14, 0);
        lv_obj_set_style_bg_color(dialog_box_, lv_color_hex(0x1E293B), 0);
        lv_obj_set_style_bg_opa(dialog_box_, LV_OPA_70, 0);
        lv_obj_set_style_border_width(dialog_box_, 1, 0);
        lv_obj_set_style_border_color(dialog_box_, lv_color_hex(0xFCD34D), 0);
        lv_obj_set_style_border_opa(dialog_box_, LV_OPA_50, 0);
        lv_obj_set_style_pad_all(dialog_box_, 8, 0);
        lv_obj_remove_flag(dialog_box_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(dialog_box_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(dialog_box_, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(dialog_box_, DialogTapCb, LV_EVENT_CLICKED, this);

        dialog_label_ = lv_label_create(dialog_box_);
        lv_obj_set_size(dialog_label_, 226, 68);
        lv_label_set_long_mode(dialog_label_, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(dialog_label_, font, 0);
        lv_obj_set_style_text_color(dialog_label_, lv_color_hex(0xFFFBEB), 0);
        lv_label_set_text(dialog_label_, "下午好，轻点我头顶可以摸头哦～");

        UpdateCharacterLocked(snap);
        UpdateStatusLocked(snap);
        UpdateDialogLocked(snap);
    }

    void OnHide() override {
        diff_cache_.UnloadAll(true);
        pose_sprite_.Unload(true);
        bg_asset_.Unload(true);
        root_ = nullptr;
        bg_img_ = nullptr;
        halo_ring_ = nullptr;
        char_group_ = nullptr;
        pose_img_ = nullptr;
        diff_img_ = nullptr;
        pat_zone_ = nullptr;
        capsule_ = nullptr;
        time_label_ = nullptr;
        link_dot_ = nullptr;
        link_label_ = nullptr;
        bat_label_ = nullptr;
        state_pill_ = nullptr;
        dialog_box_ = nullptr;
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
        if (state_pill_) lv_obj_set_style_text_font(state_pill_, font, 0);
        if (dialog_label_) lv_obj_set_style_text_font(dialog_label_, font, 0);
    }

private:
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

        // Gentle sinusoidal breathing float (~0.4 Hz) + subtle halo shimmer
        phase_ += 0.085f;
        if (phase_ > 6.2831853f) phase_ -= 6.2831853f;
        const int32_t y_ofs = static_cast<int32_t>(std::lround(std::sin(phase_) * 3.5f));
        if (char_group_ != nullptr) {
            lv_obj_set_y(char_group_, 44 + y_ofs);
        }
        if (halo_ring_ != nullptr) {
            const uint32_t halo_col = HaloColorForState(persona.effective_voice_state());
            lv_obj_set_style_bg_color(halo_ring_, lv_color_hex(halo_col), 0);
            lv_obj_set_style_border_color(halo_ring_, lv_color_hex(halo_col), 0);
            const lv_opa_t opa = static_cast<lv_opa_t>(
                45 + static_cast<int>((std::sin(phase_) + 1.0f) * 20.0f));
            lv_obj_set_style_bg_opa(halo_ring_, opa, 0);
            lv_obj_set_y(halo_ring_, 48 + (y_ofs / 2));
        }
    }

    void UpdateStatusLocked(const PhaseBStateSnapshot& snap) {
        if (time_label_ == nullptr || host_ == nullptr) return;
        const time_t now = std::time(nullptr);
        struct tm tm_buf = {};
        localtime_r(&now, &tm_buf);
        if (tm_buf.tm_year + 1900 >= 2024) {
            char tb[8];
            std::strftime(tb, sizeof(tb), "%H:%M", &tm_buf);
            lv_label_set_text(time_label_, tb);
        } else {
            lv_label_set_text(time_label_, "--:--");
        }

        const uint32_t dot_col = ServerLinkDotColor(snap.link_visual);
        lv_obj_set_style_bg_color(link_dot_, lv_color_hex(dot_col), 0);
        lv_label_set_text(link_label_, ServerLinkText(snap.link_visual));

        if (snap.telemetry.has_battery) {
            char bat[24];
            std::snprintf(bat, sizeof(bat), "%s %u%%%s",
                          BatterySymbol(snap.telemetry.battery_pct),
                          static_cast<unsigned>(snap.telemetry.battery_pct),
                          snap.telemetry.charging ? LV_SYMBOL_CHARGE : "");
            lv_label_set_text(bat_label_, bat);
        } else {
            lv_label_set_text(bat_label_, "");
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
        } else if (persona.is_winking(snap.now_ms)) {
            lv_label_set_text(dialog_label_, "咔嚓！让我看清楚啦～");
        } else if (snap.muted) {
            lv_label_set_text(dialog_label_, "麦克风已静音，小瑞正在小憩…");
        } else {
            lv_label_set_text(dialog_label_, "轻唤我即可对话，左滑切换主题～");
        }
    }

    static void HeadPatClickCb(lv_event_t* e) {
        auto* self = static_cast<AnimeTheaterView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->Persona().TriggerHeadPat(self->host_->CurrentNowMs());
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
    lv_obj_t* halo_ring_ = nullptr;
    lv_obj_t* char_group_ = nullptr;
    lv_obj_t* pose_img_ = nullptr;
    lv_obj_t* diff_img_ = nullptr;
    lv_obj_t* pat_zone_ = nullptr;
    lv_obj_t* capsule_ = nullptr;
    lv_obj_t* time_label_ = nullptr;
    lv_obj_t* link_dot_ = nullptr;
    lv_obj_t* link_label_ = nullptr;
    lv_obj_t* bat_label_ = nullptr;
    lv_obj_t* state_pill_ = nullptr;
    lv_obj_t* dialog_box_ = nullptr;
    lv_obj_t* dialog_label_ = nullptr;

    ManagedRgb565Background bg_asset_;
    ManagedRgb565A8Sprite pose_sprite_;
    ManagedRgb565A8SpriteCache<4> diff_cache_;
    float phase_ = 0.0f;
};

}  // namespace

std::unique_ptr<PhaseBView> CreateAnimeTheaterView() {
    return std::make_unique<AnimeTheaterView>();
}

}  // namespace hm
