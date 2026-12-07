// SPDX-License-Identifier: AGPL-3.0-only
// Screen 4: Cyber Spectrum & Quick Control Deck (0 KB image PSRAM).
// Deep black backdrop + left 8-band live audio spectrum + right 2x2 large touch tiles:
//   [拍照看看] [麦克风静音] [背光亮度 25/60/95%] [音量调节 -/+].

#include "phase_b_view.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace hm {

namespace {

constexpr uint32_t kCyberBg = 0x0B0E14;
constexpr uint32_t kPanelBg = 0x121826;
constexpr uint32_t kPanelBorder = 0x1E293B;
constexpr uint32_t kCyan = 0x22D3EE;
constexpr uint32_t kEmerald = 0x34D399;
constexpr uint32_t kAmber = 0xFBBF24;
constexpr uint32_t kCoral = 0xFB7185;
constexpr uint32_t kViolet = 0xA78BFA;

class CyberDeckView final : public PhaseBView {
public:
    void OnShow(lv_obj_t* parent, PhaseBViewHost* host, const PhaseBStateSnapshot& snap) override {
        host_ = host;
        root_ = parent;
        const lv_font_t* font = host_->ActiveFont();

        bg_ = lv_obj_create(root_);
        lv_obj_set_pos(bg_, 0, 0);
        lv_obj_set_size(bg_, LV_HOR_RES, LV_VER_RES);
        lv_obj_set_style_radius(bg_, 0, 0);
        lv_obj_set_style_bg_color(bg_, lv_color_hex(kCyberBg), 0);
        lv_obj_set_style_bg_opa(bg_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(bg_, 0, 0);
        lv_obj_set_style_pad_all(bg_, 0, 0);
        lv_obj_remove_flag(bg_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(bg_, LV_OBJ_FLAG_CLICKABLE);

        // Left: 8-band audio spectrum panel (186x276)
        spec_panel_ = lv_obj_create(bg_);
        lv_obj_set_pos(spec_panel_, 12, 12);
        lv_obj_set_size(spec_panel_, 186, 276);
        lv_obj_set_style_radius(spec_panel_, 14, 0);
        lv_obj_set_style_bg_color(spec_panel_, lv_color_hex(kPanelBg), 0);
        lv_obj_set_style_bg_opa(spec_panel_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(spec_panel_, 1, 0);
        lv_obj_set_style_border_color(spec_panel_, lv_color_hex(kPanelBorder), 0);
        lv_obj_set_style_pad_all(spec_panel_, 0, 0);
        lv_obj_remove_flag(spec_panel_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(spec_panel_, LV_OBJ_FLAG_CLICKABLE);

        spec_title_ = lv_label_create(spec_panel_);
        lv_obj_set_pos(spec_title_, 12, 10);
        lv_obj_set_style_text_font(spec_title_, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(spec_title_, lv_color_hex(kCyan), 0);
        lv_label_set_text(spec_title_, "SPECTRUM 8CH");

        spec_meta_ = lv_label_create(spec_panel_);
        lv_obj_set_pos(spec_meta_, 12, 30);
        lv_obj_set_width(spec_meta_, 162);
        lv_obj_set_style_text_font(spec_meta_, font, 0);
        lv_obj_set_style_text_color(spec_meta_, lv_color_hex(0x94A3B8), 0);
        lv_label_set_text(spec_meta_, "MIC · 0%");

        static constexpr uint32_t kBarColors[8] = {
            0x22D3EE, 0x2DD4BF, 0x34D399, 0xA3E635,
            0xFACC15, 0xFB923C, 0xFB7185, 0xC084FC,
        };
        for (int i = 0; i < 8; ++i) {
            bars_[i] = lv_obj_create(spec_panel_);
            lv_obj_set_style_radius(bars_[i], 4, 0);
            lv_obj_set_style_border_width(bars_[i], 0, 0);
            lv_obj_set_style_bg_color(bars_[i], lv_color_hex(kBarColors[i]), 0);
            lv_obj_set_style_bg_opa(bars_[i], LV_OPA_COVER, 0);
            lv_obj_remove_flag(bars_[i], LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_remove_flag(bars_[i], LV_OBJ_FLAG_CLICKABLE);
            smooth_bars_[i] = 8.0f;
            lv_obj_set_pos(bars_[i], 13 + i * 21, 254);
            lv_obj_set_size(bars_[i], 14, 8);
        }

        // Right: 2x2 quick control touch tiles
        auto make_tile = [this](int x, int y, uint32_t accent, lv_event_cb_t cb) -> lv_obj_t* {
            lv_obj_t* tile = lv_obj_create(bg_);
            lv_obj_set_pos(tile, x, y);
            lv_obj_set_size(tile, 124, 130);
            lv_obj_set_style_radius(tile, 14, 0);
            lv_obj_set_style_bg_color(tile, lv_color_hex(kPanelBg), 0);
            lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(tile, 2, 0);
            lv_obj_set_style_border_color(tile, lv_color_hex(accent), 0);
            lv_obj_set_style_pad_all(tile, 0, 0);
            lv_obj_remove_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
            if (cb != nullptr) {
                lv_obj_set_style_bg_color(tile, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
                lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
                lv_obj_add_event_cb(tile, cb, LV_EVENT_CLICKED, this);
            } else {
                lv_obj_remove_flag(tile, LV_OBJ_FLAG_CLICKABLE);
            }
            return tile;
        };

        // Tile 1: Camera Snap ("拍照看看")
        tile_cam_ = make_tile(210, 14, kCyan, CamTapCb);
        cam_icon_ = lv_label_create(tile_cam_);
        lv_obj_set_pos(cam_icon_, 14, 16);
        lv_obj_set_style_text_font(cam_icon_, &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_color(cam_icon_, lv_color_hex(kCyan), 0);
        lv_label_set_text(cam_icon_, LV_SYMBOL_EYE_OPEN);

        cam_title_ = lv_label_create(tile_cam_);
        lv_obj_set_pos(cam_title_, 14, 58);
        lv_obj_set_style_text_font(cam_title_, font, 0);
        lv_obj_set_style_text_color(cam_title_, lv_color_hex(0xF8FAFC), 0);
        lv_label_set_text(cam_title_, "拍照看看");

        cam_sub_ = lv_label_create(tile_cam_);
        lv_obj_set_pos(cam_sub_, 14, 88);
        lv_obj_set_width(cam_sub_, 96);
        lv_obj_set_style_text_font(cam_sub_, font, 0);
        lv_obj_set_style_text_color(cam_sub_, lv_color_hex(0x94A3B8), 0);
        lv_label_set_text(cam_sub_, "未接模组");

        // Tile 2: Mic Mute ("麦克风静音")
        tile_mute_ = make_tile(344, 14, kEmerald, MuteTapCb);
        mute_icon_ = lv_label_create(tile_mute_);
        lv_obj_set_pos(mute_icon_, 14, 16);
        lv_obj_set_style_text_font(mute_icon_, &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_color(mute_icon_, lv_color_hex(kEmerald), 0);
        lv_label_set_text(mute_icon_, LV_SYMBOL_AUDIO);

        mute_title_ = lv_label_create(tile_mute_);
        lv_obj_set_pos(mute_title_, 14, 58);
        lv_obj_set_style_text_font(mute_title_, font, 0);
        lv_obj_set_style_text_color(mute_title_, lv_color_hex(0xF8FAFC), 0);
        lv_label_set_text(mute_title_, "麦克风");

        mute_sub_ = lv_label_create(tile_mute_);
        lv_obj_set_pos(mute_sub_, 14, 88);
        lv_obj_set_width(mute_sub_, 96);
        lv_obj_set_style_text_font(mute_sub_, font, 0);
        lv_obj_set_style_text_color(mute_sub_, lv_color_hex(kEmerald), 0);
        lv_label_set_text(mute_sub_, "监听中");

        // Tile 3: Backlight Brightness Cycle ("背光亮度")
        tile_bl_ = make_tile(210, 156, kAmber, BrightnessTapCb);
        bl_icon_ = lv_label_create(tile_bl_);
        lv_obj_set_pos(bl_icon_, 14, 16);
        lv_obj_set_style_text_font(bl_icon_, &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_color(bl_icon_, lv_color_hex(kAmber), 0);
        lv_label_set_text(bl_icon_, LV_SYMBOL_TINT);

        bl_title_ = lv_label_create(tile_bl_);
        lv_obj_set_pos(bl_title_, 14, 58);
        lv_obj_set_style_text_font(bl_title_, font, 0);
        lv_obj_set_style_text_color(bl_title_, lv_color_hex(0xF8FAFC), 0);
        lv_label_set_text(bl_title_, "背光亮度");

        bl_sub_ = lv_label_create(tile_bl_);
        lv_obj_set_pos(bl_sub_, 14, 88);
        lv_obj_set_width(bl_sub_, 96);
        lv_obj_set_style_text_font(bl_sub_, font, 0);
        lv_obj_set_style_text_color(bl_sub_, lv_color_hex(kAmber), 0);
        lv_label_set_text(bl_sub_, "60%");

        // Tile 4: Volume Step ("音量调节" visual card + unclipped large - / + buttons on bg_)
        tile_vol_ = make_tile(344, 156, kViolet, nullptr);
        vol_icon_ = lv_label_create(tile_vol_);
        lv_obj_set_pos(vol_icon_, 14, 12);
        lv_obj_set_style_text_font(vol_icon_, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(vol_icon_, lv_color_hex(kViolet), 0);
        lv_label_set_text(vol_icon_, LV_SYMBOL_VOLUME_MAX);

        vol_val_ = lv_label_create(tile_vol_);
        lv_obj_set_pos(vol_val_, 48, 12);
        lv_obj_set_width(vol_val_, 64);
        lv_obj_set_style_text_align(vol_val_, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_font(vol_val_, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(vol_val_, lv_color_hex(0xF8FAFC), 0);
        lv_label_set_text(vol_val_, "65%");

        vol_title_ = lv_label_create(tile_vol_);
        lv_obj_set_pos(vol_title_, 14, 44);
        lv_obj_set_style_text_font(vol_title_, font, 0);
        lv_obj_set_style_text_color(vol_title_, lv_color_hex(0xCBD5E1), 0);
        lv_label_set_text(vol_title_, "音量调节");

        // Place - / + directly on bg_ (unclipped by tile_vol_) with zero padding, generous
        // symmetric hit targets (52x54 + 4px ext_click_area -> exact midpoint split at x=406),
        // and visible pressed highlight.
        vol_minus_btn_ = lv_obj_create(bg_);
        lv_obj_set_pos(vol_minus_btn_, 350, 224);
        lv_obj_set_size(vol_minus_btn_, 52, 54);
        lv_obj_set_ext_click_area(vol_minus_btn_, 4);
        lv_obj_set_style_radius(vol_minus_btn_, 10, 0);
        lv_obj_set_style_pad_all(vol_minus_btn_, 0, 0);
        lv_obj_set_style_bg_color(vol_minus_btn_, lv_color_hex(0x1E293B), 0);
        lv_obj_set_style_bg_color(vol_minus_btn_, lv_color_hex(0x4C1D95), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(vol_minus_btn_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(vol_minus_btn_, 1, 0);
        lv_obj_set_style_border_color(vol_minus_btn_, lv_color_hex(kViolet), 0);
        lv_obj_remove_flag(vol_minus_btn_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(vol_minus_btn_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(vol_minus_btn_, VolDownCb, LV_EVENT_CLICKED, this);
        lv_obj_move_foreground(vol_minus_btn_);

        lv_obj_t* m_lbl = lv_label_create(vol_minus_btn_);
        lv_obj_set_style_text_font(m_lbl, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(m_lbl, lv_color_hex(0xF8FAFC), 0);
        lv_label_set_text(m_lbl, LV_SYMBOL_MINUS);
        lv_obj_center(m_lbl);
        lv_obj_remove_flag(m_lbl, LV_OBJ_FLAG_CLICKABLE);

        vol_plus_btn_ = lv_obj_create(bg_);
        lv_obj_set_pos(vol_plus_btn_, 410, 224);
        lv_obj_set_size(vol_plus_btn_, 52, 54);
        lv_obj_set_ext_click_area(vol_plus_btn_, 4);
        lv_obj_set_style_radius(vol_plus_btn_, 10, 0);
        lv_obj_set_style_pad_all(vol_plus_btn_, 0, 0);
        lv_obj_set_style_bg_color(vol_plus_btn_, lv_color_hex(0x1E293B), 0);
        lv_obj_set_style_bg_color(vol_plus_btn_, lv_color_hex(0x4C1D95), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(vol_plus_btn_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(vol_plus_btn_, 1, 0);
        lv_obj_set_style_border_color(vol_plus_btn_, lv_color_hex(kViolet), 0);
        lv_obj_remove_flag(vol_plus_btn_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(vol_plus_btn_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(vol_plus_btn_, VolUpCb, LV_EVENT_CLICKED, this);
        lv_obj_move_foreground(vol_plus_btn_);

        lv_obj_t* p_lbl = lv_label_create(vol_plus_btn_);
        lv_obj_set_style_text_font(p_lbl, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(p_lbl, lv_color_hex(0xF8FAFC), 0);
        lv_label_set_text(p_lbl, LV_SYMBOL_PLUS);
        lv_obj_center(p_lbl);
        lv_obj_remove_flag(p_lbl, LV_OBJ_FLAG_CLICKABLE);

        prev_bar_h_.fill(-1);
        prev_spec_energy_ = -1;
        prev_spec_playback_ = -1;
        UpdateTilesLocked(snap);
        UpdateSpectrumLocked(snap);
    }

    void OnHide() override {
        root_ = nullptr;
        bg_ = nullptr;
        spec_panel_ = nullptr;
        spec_title_ = nullptr;
        spec_meta_ = nullptr;
        for (auto*& b : bars_) b = nullptr;
        tile_cam_ = nullptr;
        cam_icon_ = nullptr;
        cam_title_ = nullptr;
        cam_sub_ = nullptr;
        tile_mute_ = nullptr;
        mute_icon_ = nullptr;
        mute_title_ = nullptr;
        mute_sub_ = nullptr;
        tile_bl_ = nullptr;
        bl_icon_ = nullptr;
        bl_title_ = nullptr;
        bl_sub_ = nullptr;
        tile_vol_ = nullptr;
        vol_icon_ = nullptr;
        vol_val_ = nullptr;
        vol_title_ = nullptr;
        vol_minus_btn_ = nullptr;
        vol_plus_btn_ = nullptr;
    }

    void OnFastTick(const PhaseBStateSnapshot& snap) override {
        UpdateSpectrumLocked(snap);
    }

    void OnSlowTick(const PhaseBStateSnapshot& snap) override {
        UpdateTilesLocked(snap);
    }

    void OnStateChanged(const PhaseBStateSnapshot& snap) override {
        UpdateTilesLocked(snap);
    }

    void OnFontChanged(const lv_font_t* font) override {
        if (spec_meta_) lv_obj_set_style_text_font(spec_meta_, font, 0);
        if (cam_title_) lv_obj_set_style_text_font(cam_title_, font, 0);
        if (cam_sub_) lv_obj_set_style_text_font(cam_sub_, font, 0);
        if (mute_title_) lv_obj_set_style_text_font(mute_title_, font, 0);
        if (mute_sub_) lv_obj_set_style_text_font(mute_sub_, font, 0);
        if (bl_title_) lv_obj_set_style_text_font(bl_title_, font, 0);
        if (bl_sub_) lv_obj_set_style_text_font(bl_sub_, font, 0);
        if (vol_title_) lv_obj_set_style_text_font(vol_title_, font, 0);
    }

private:
    void UpdateSpectrumLocked(const PhaseBStateSnapshot& snap) {
        if (spec_panel_ == nullptr) return;
        constexpr int32_t kMaxBarH = 196;
        constexpr int32_t kBaseBottomY = 264;
        for (int i = 0; i < 8; ++i) {
            if (bars_[i] == nullptr) continue;
            const float target =
                8.0f + (static_cast<float>(snap.audio_bands[i]) * static_cast<float>(kMaxBarH - 8)) /
                           100.0f;
            if (target > smooth_bars_[i]) {
                smooth_bars_[i] = target;
            } else {
                smooth_bars_[i] = smooth_bars_[i] * 0.78f + target * 0.22f;
            }
            const int32_t h = std::clamp<int32_t>(static_cast<int32_t>(std::lround(smooth_bars_[i])),
                                                  8, kMaxBarH);
            if (h != prev_bar_h_[i]) {
                prev_bar_h_[i] = h;
                lv_obj_set_size(bars_[i], 14, h);
                lv_obj_set_y(bars_[i], kBaseBottomY - h);
            }
        }
        const int pb_flag = snap.audio_from_playback ? 1 : 0;
        const int energy = static_cast<int>(snap.audio_energy);
        if (spec_meta_ != nullptr &&
            (pb_flag != prev_spec_playback_ || energy != prev_spec_energy_)) {
            prev_spec_playback_ = pb_flag;
            prev_spec_energy_ = energy;
            char mb[32];
            std::snprintf(mb, sizeof(mb), "%s · %u%%",
                          snap.audio_from_playback ? "SPK" : "MIC",
                          static_cast<unsigned>(snap.audio_energy));
            lv_label_set_text(spec_meta_, mb);
        }
    }

    void UpdateTilesLocked(const PhaseBStateSnapshot& snap) {
        if (tile_cam_ == nullptr) return;
        if (snap.camera_ready) {
            lv_label_set_text(cam_sub_,
                              snap.camera_sensor_name.empty() ? "就绪 · 点击抓拍"
                                                              : snap.camera_sensor_name.c_str());
            lv_obj_set_style_text_color(cam_sub_, lv_color_hex(kCyan), 0);
            lv_obj_set_style_border_color(tile_cam_, lv_color_hex(kCyan), 0);
        } else {
            lv_label_set_text(cam_sub_, "未接模组");
            lv_obj_set_style_text_color(cam_sub_, lv_color_hex(0x64748B), 0);
            lv_obj_set_style_border_color(tile_cam_, lv_color_hex(0x334155), 0);
        }

        const uint32_t mute_col = snap.muted ? kCoral : kEmerald;
        lv_label_set_text(mute_icon_, snap.muted ? LV_SYMBOL_MUTE : LV_SYMBOL_AUDIO);
        lv_obj_set_style_text_color(mute_icon_, lv_color_hex(mute_col), 0);
        lv_obj_set_style_border_color(tile_mute_, lv_color_hex(mute_col), 0);
        lv_label_set_text(mute_sub_, snap.muted ? "已静音" : "监听中");
        lv_obj_set_style_text_color(mute_sub_, lv_color_hex(mute_col), 0);

        char bl_buf[24];
        std::snprintf(bl_buf, sizeof(bl_buf), "%u%%%s",
                      static_cast<unsigned>(snap.brightness_pct),
                      snap.backlight_dimmed ? " 节能" : "");
        lv_label_set_text(bl_sub_, bl_buf);

        char v_buf[16];
        std::snprintf(v_buf, sizeof(v_buf), "%d%%", snap.volume_pct);
        lv_label_set_text(vol_val_, v_buf);
    }

    static void CamTapCb(lv_event_t* e) {
        auto* self = static_cast<CyberDeckView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->RequestCameraCapture();
    }

    static void MuteTapCb(lv_event_t* e) {
        auto* self = static_cast<CyberDeckView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->RequestMuteToggle();
    }

    static void BrightnessTapCb(lv_event_t* e) {
        auto* self = static_cast<CyberDeckView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->RequestBrightnessCycle();
    }

    static void VolDownCb(lv_event_t* e) {
        auto* self = static_cast<CyberDeckView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->RequestVolumeStep(-10);
    }

    static void VolUpCb(lv_event_t* e) {
        auto* self = static_cast<CyberDeckView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->RequestVolumeStep(+10);
    }

    PhaseBViewHost* host_ = nullptr;
    lv_obj_t* root_ = nullptr;
    lv_obj_t* bg_ = nullptr;
    lv_obj_t* spec_panel_ = nullptr;
    lv_obj_t* spec_title_ = nullptr;
    lv_obj_t* spec_meta_ = nullptr;
    lv_obj_t* bars_[8] = {};
    std::array<float, 8> smooth_bars_{};
    std::array<int32_t, 8> prev_bar_h_{};
    int prev_spec_energy_ = -1;
    int prev_spec_playback_ = -1;

    lv_obj_t* tile_cam_ = nullptr;
    lv_obj_t* cam_icon_ = nullptr;
    lv_obj_t* cam_title_ = nullptr;
    lv_obj_t* cam_sub_ = nullptr;

    lv_obj_t* tile_mute_ = nullptr;
    lv_obj_t* mute_icon_ = nullptr;
    lv_obj_t* mute_title_ = nullptr;
    lv_obj_t* mute_sub_ = nullptr;

    lv_obj_t* tile_bl_ = nullptr;
    lv_obj_t* bl_icon_ = nullptr;
    lv_obj_t* bl_title_ = nullptr;
    lv_obj_t* bl_sub_ = nullptr;

    lv_obj_t* tile_vol_ = nullptr;
    lv_obj_t* vol_icon_ = nullptr;
    lv_obj_t* vol_val_ = nullptr;
    lv_obj_t* vol_title_ = nullptr;
    lv_obj_t* vol_minus_btn_ = nullptr;
    lv_obj_t* vol_plus_btn_ = nullptr;
};

}  // namespace

std::unique_ptr<PhaseBView> CreateCyberDeckView() {
    return std::make_unique<CyberDeckView>();
}

}  // namespace hm
