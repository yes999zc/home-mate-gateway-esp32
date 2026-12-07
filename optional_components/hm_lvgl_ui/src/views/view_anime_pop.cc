// SPDX-License-Identifier: AGPL-3.0-only
// Screen 2: XiaoRui-chan Trendy Pop (ZZZ / Persona-inspired charcoal halftone backdrop +
// 2.5-head white-edge chibi sticker + bold italic clock + angular status badge + 7-band wave).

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

const char* StateTagPop(XiaoRuiVoiceState state) {
    switch (state) {
        case XiaoRuiVoiceState::kListening:
        case XiaoRuiVoiceState::kWake:
            return "LISTEN // 在听";
        case XiaoRuiVoiceState::kThinking:
            return "THINK // 思考";
        case XiaoRuiVoiceState::kSpeaking:
            return "SPEAK // 在说";
        case XiaoRuiVoiceState::kMusic:
            return "MUSIC // 律动";
        case XiaoRuiVoiceState::kMuted:
            return "SLEEP // 静音";
        case XiaoRuiVoiceState::kError:
            return "ALERT // 异常";
        case XiaoRuiVoiceState::kIdle:
        default:
            return "READY // 待命";
    }
}

class AnimePopView final : public PhaseBView {
public:
    void OnShow(lv_obj_t* parent, PhaseBViewHost* host, const PhaseBStateSnapshot& snap) override {
        host_ = host;
        root_ = parent;
        const lv_font_t* font = host_->ActiveFont();

        // 1. Official ZZZ-style halftone pop backdrop (480x320)
        bg_img_ = lv_image_create(root_);
        lv_obj_set_pos(bg_img_, 0, 0);
        lv_obj_set_size(bg_img_, LV_HOR_RES, LV_VER_RES);
        lv_obj_remove_flag(bg_img_, LV_OBJ_FLAG_CLICKABLE);
        bg_asset_.LoadJpeg(host_, "s2_bg.jpg", bg_img_);

        // 2. Right-aligned 2.5-head chibi sticker group (210x250)
        char_group_ = lv_obj_create(root_);
        lv_obj_set_pos(char_group_, 260, 56);
        lv_obj_set_size(char_group_, ui_assets::kS2PoseWidth, ui_assets::kS2PoseHeight);
        lv_obj_set_style_bg_opa(char_group_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(char_group_, 0, 0);
        lv_obj_set_style_pad_all(char_group_, 0, 0);
        lv_obj_remove_flag(char_group_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(char_group_, LV_OBJ_FLAG_CLICKABLE);

        pose_img_ = lv_image_create(char_group_);
        lv_obj_set_pos(pose_img_, 0, 0);
        lv_obj_remove_flag(pose_img_, LV_OBJ_FLAG_CLICKABLE);

        diff_img_ = lv_image_create(char_group_);
        lv_obj_set_pos(diff_img_, ui_assets::kS2DiffOffsetX, ui_assets::kS2DiffOffsetY);
        lv_obj_remove_flag(diff_img_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(diff_img_, LV_OBJ_FLAG_HIDDEN);

        // 3. Top-left bold skewed pop clock card
        clock_card_ = lv_obj_create(root_);
        lv_obj_set_pos(clock_card_, 14, 14);
        lv_obj_set_size(clock_card_, 230, 86);
        lv_obj_set_style_radius(clock_card_, 8, 0);
        lv_obj_set_style_bg_color(clock_card_, lv_color_hex(0x0B0F17), 0);
        lv_obj_set_style_bg_opa(clock_card_, LV_OPA_80, 0);
        lv_obj_set_style_border_width(clock_card_, 2, 0);
        lv_obj_set_style_border_color(clock_card_, lv_color_hex(0xFACC15), 0);
        lv_obj_set_style_pad_all(clock_card_, 0, 0);
        lv_obj_remove_flag(clock_card_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(clock_card_, LV_OBJ_FLAG_CLICKABLE);

        meta_label_ = lv_label_create(clock_card_);
        lv_obj_set_pos(meta_label_, 10, 4);
        lv_obj_set_width(meta_label_, 208);
        lv_label_set_long_mode(meta_label_, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_align(meta_label_, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_font(meta_label_, font, 0);
        lv_obj_set_style_text_color(meta_label_, lv_color_hex(0x22D3EE), 0);
        lv_label_set_text(meta_label_, "");

        clock_label_ = lv_label_create(clock_card_);
        lv_obj_set_pos(clock_label_, 16, 24);
        lv_obj_set_style_text_font(clock_label_, &lv_font_montserrat_48, 0);
        lv_obj_set_style_text_color(clock_label_, lv_color_hex(0xFACC15), 0);
        lv_obj_set_style_transform_skew_x(clock_label_, -140, 0);
        lv_label_set_text(clock_label_, "--:--");

        // 4. Angular status badge
        badge_card_ = lv_obj_create(root_);
        lv_obj_set_pos(badge_card_, 14, 110);
        lv_obj_set_size(badge_card_, 230, 44);
        lv_obj_set_style_radius(badge_card_, 6, 0);
        lv_obj_set_style_bg_color(badge_card_, lv_color_hex(0x111827), 0);
        lv_obj_set_style_bg_opa(badge_card_, LV_OPA_90, 0);
        lv_obj_set_style_border_width(badge_card_, 4, 0);
        lv_obj_set_style_border_side(badge_card_, LV_BORDER_SIDE_LEFT, 0);
        lv_obj_set_style_border_color(badge_card_, lv_color_hex(0x22D3EE), 0);
        lv_obj_set_style_pad_all(badge_card_, 0, 0);
        lv_obj_remove_flag(badge_card_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(badge_card_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(badge_card_, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(badge_card_, TapActionCb, LV_EVENT_CLICKED, this);

        badge_label_ = lv_label_create(badge_card_);
        lv_obj_set_pos(badge_label_, 10, 10);
        lv_obj_set_width(badge_label_, 208);
        lv_obj_set_style_text_font(badge_label_, font, 0);
        lv_obj_set_style_text_color(badge_label_, lv_color_hex(0xF8FAFC), 0);
        lv_label_set_text(badge_label_, "READY // 待命");

        // 5. 7-band real-time audio spectrum card
        wave_card_ = lv_obj_create(root_);
        lv_obj_set_pos(wave_card_, 14, 166);
        lv_obj_set_size(wave_card_, 230, 126);
        lv_obj_set_style_radius(wave_card_, 10, 0);
        lv_obj_set_style_bg_color(wave_card_, lv_color_hex(0x0B0F17), 0);
        lv_obj_set_style_bg_opa(wave_card_, LV_OPA_80, 0);
        lv_obj_set_style_border_width(wave_card_, 1, 0);
        lv_obj_set_style_border_color(wave_card_, lv_color_hex(0x22D3EE), 0);
        lv_obj_set_style_pad_all(wave_card_, 0, 0);
        lv_obj_remove_flag(wave_card_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(wave_card_, LV_OBJ_FLAG_CLICKABLE);

        wave_title_ = lv_label_create(wave_card_);
        lv_obj_set_pos(wave_title_, 12, 8);
        lv_obj_set_style_text_font(wave_title_, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(wave_title_, lv_color_hex(0x94A3B8), 0);
        lv_label_set_text(wave_title_, "7-BAND PULSE");

        for (int i = 0; i < 7; ++i) {
            bars_[i] = lv_obj_create(wave_card_);
            lv_obj_set_style_radius(bars_[i], 4, 0);
            lv_obj_set_style_border_width(bars_[i], 0, 0);
            lv_obj_set_style_bg_color(
                bars_[i], lv_color_hex((i % 2 == 0) ? 0x22D3EE : 0xFACC15), 0);
            lv_obj_set_style_bg_opa(bars_[i], LV_OPA_COVER, 0);
            lv_obj_remove_flag(bars_[i], LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_remove_flag(bars_[i], LV_OBJ_FLAG_CLICKABLE);
            smooth_bars_[i] = 6.0f;
            lv_obj_set_pos(bars_[i], 14 + i * 30, 108);
            lv_obj_set_size(bars_[i], 20, 6);
        }

        UpdateCharacterLocked(snap);
        UpdateStatusLocked(snap);
        UpdateWaveLocked(snap);
    }

    void OnHide() override {
        diff_cache_.UnloadAll(true);
        pose_sprite_.Unload(true);
        bg_asset_.Unload(true);
        root_ = nullptr;
        bg_img_ = nullptr;
        char_group_ = nullptr;
        pose_img_ = nullptr;
        diff_img_ = nullptr;
        clock_card_ = nullptr;
        clock_label_ = nullptr;
        meta_label_ = nullptr;
        badge_card_ = nullptr;
        badge_label_ = nullptr;
        wave_card_ = nullptr;
        wave_title_ = nullptr;
        for (auto*& b : bars_) b = nullptr;
    }

    void OnFastTick(const PhaseBStateSnapshot& snap) override {
        UpdateCharacterLocked(snap);
        UpdateWaveLocked(snap);
    }

    void OnSlowTick(const PhaseBStateSnapshot& snap) override {
        UpdateStatusLocked(snap);
    }

    void OnStateChanged(const PhaseBStateSnapshot& snap) override {
        UpdateCharacterLocked(snap);
        UpdateStatusLocked(snap);
    }

    void OnFontChanged(const lv_font_t* font) override {
        if (meta_label_) lv_obj_set_style_text_font(meta_label_, font, 0);
        if (badge_label_) lv_obj_set_style_text_font(badge_label_, font, 0);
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
        const int32_t amp = (snap.audio_energy > 25) ? 4 : 2;
        const int32_t y_ofs =
            static_cast<int32_t>(std::lround(std::sin(bounce_phase_) * static_cast<float>(amp)));
        if (char_group_ != nullptr) {
            lv_obj_set_y(char_group_, 56 + y_ofs);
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

        if (snap.telemetry.has_battery) {
            char mb[32];
            std::snprintf(mb, sizeof(mb), "%s · %u%%%s",
                          ServerLinkText(snap.link_visual),
                          static_cast<unsigned>(snap.telemetry.battery_pct),
                          snap.telemetry.charging ? "+" : "");
            lv_label_set_text(meta_label_, mb);
        } else {
            lv_label_set_text(meta_label_, ServerLinkText(snap.link_visual));
        }

        const XiaoRuiVoiceState vs = host_->Persona().effective_voice_state();
        lv_label_set_text(badge_label_, StateTagPop(vs));
        const uint32_t accent =
            (vs == XiaoRuiVoiceState::kSpeaking)
                ? 0xFB7185
                : ((vs == XiaoRuiVoiceState::kMuted) ? 0x94A3B8 : 0x22D3EE);
        lv_obj_set_style_border_color(badge_card_, lv_color_hex(accent), 0);
    }

    void UpdateWaveLocked(const PhaseBStateSnapshot& snap) {
        if (wave_card_ == nullptr) return;
        constexpr int32_t kMaxBarH = 78;
        constexpr int32_t kBaseBottomY = 114;
        for (int i = 0; i < 7; ++i) {
            if (bars_[i] == nullptr) continue;
            const float target =
                6.0f + (static_cast<float>(snap.audio_bands[i]) * static_cast<float>(kMaxBarH - 6)) /
                           100.0f;
            if (target > smooth_bars_[i]) {
                smooth_bars_[i] = target;
            } else {
                smooth_bars_[i] = smooth_bars_[i] * 0.78f + target * 0.22f;
            }
            const int32_t h = std::clamp<int32_t>(static_cast<int32_t>(std::lround(smooth_bars_[i])),
                                                  6, kMaxBarH);
            lv_obj_set_size(bars_[i], 20, h);
            lv_obj_set_y(bars_[i], kBaseBottomY - h);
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
    lv_obj_t* char_group_ = nullptr;
    lv_obj_t* pose_img_ = nullptr;
    lv_obj_t* diff_img_ = nullptr;
    lv_obj_t* clock_card_ = nullptr;
    lv_obj_t* clock_label_ = nullptr;
    lv_obj_t* meta_label_ = nullptr;
    lv_obj_t* badge_card_ = nullptr;
    lv_obj_t* badge_label_ = nullptr;
    lv_obj_t* wave_card_ = nullptr;
    lv_obj_t* wave_title_ = nullptr;
    lv_obj_t* bars_[7] = {};
    std::array<float, 7> smooth_bars_{};

    ManagedRgb565Background bg_asset_;
    ManagedRgb565A8Sprite pose_sprite_;
    ManagedRgb565A8SpriteCache<4> diff_cache_;
    float bounce_phase_ = 0.0f;
};

}  // namespace

std::unique_ptr<PhaseBView> CreateAnimePopView() {
    return std::make_unique<AnimePopView>();
}

}  // namespace hm
