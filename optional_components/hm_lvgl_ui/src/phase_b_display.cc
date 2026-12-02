// SPDX-License-Identifier: AGPL-3.0-only
// Tier 1 (CONFIG_HM_UI_LANDSCAPE_35): 480x320 Paper-and-Ink Persona Phase B UI.
// Enforces: zero lv_refr_now in callbacks, zero DisplayLockGuard in esp_timer,
// strict DisplayImage validation + one-shot auto-dismiss + immediate PSRAM release.

#include "phase_b_display.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <src/misc/cache/instance/lv_image_cache.h>
#include <sys/time.h>

#include "cbin_font.h"
#include "chrome_dino_sprites.h"
#include "display_image_decoder.h"
#include "display_image_rgb565.h"
#include "hermes_face_64x72.h"
#include "protocol/image_validator.h"
#include "touch_ft6336.h"

namespace hm {

namespace {
constexpr const char* kTag = "HM_PHASE_B";
constexpr uint32_t kPaperBg = 0xF2EEE1;
constexpr uint32_t kCardBg = 0xF7F3E8;
constexpr uint32_t kDarkInk = 0x202B2D;
constexpr uint32_t kMutedInk = 0x6B7372;
constexpr uint32_t kRuleColor = 0xD8D5C6;

size_t NextUtf8Boundary(const std::string& s, size_t pos) {
    if (pos >= s.size()) return s.size();
    const unsigned char c = static_cast<unsigned char>(s[pos]);
    size_t step = 1;
    if ((c & 0xE0) == 0xC0) step = 2;
    else if ((c & 0xF0) == 0xE0) step = 3;
    else if ((c & 0xF8) == 0xF0) step = 4;
    return std::min(s.size(), pos + step);
}
}  // namespace

PhaseBDisplay::PhaseBDisplay(SpiLcdPanel* panel) : panel_(panel) {}

PhaseBDisplay::~PhaseBDisplay() {
    DisplayLockGuard lock;
    if (lock) {
        DismissMediaLocked();
        if (phase_b_timer_) lv_timer_delete(phase_b_timer_);
        if (a_dino_timer_) lv_timer_delete(a_dino_timer_);
        if (game_timer_) lv_timer_delete(game_timer_);
        if (type_timer_) lv_timer_delete(type_timer_);
        if (rotation_timer_) lv_timer_delete(rotation_timer_);
        if (cbin_font_) cbin_font_delete(cbin_font_);
    }
}

const lv_font_t* PhaseBDisplay::ActiveFont() const {
    return (cbin_font_ != nullptr) ? cbin_font_ : &lv_font_montserrat_14;
}

const char* PhaseBDisplay::StateLabelZh() const {
    if (muted_ || assistant_state_ == "muted") return "静音";
    if (assistant_state_ == "listening" || assistant_state_ == "wake") return "在听";
    if (assistant_state_ == "thinking") return "思考";
    if (assistant_state_ == "speaking") return "在说";
    if (assistant_state_ == "music") return "音乐";
    if (assistant_state_ == "error") return "异常";
    return telemetry_.full_duplex ? "聊天" : "空闲";
}

const char* PhaseBDisplay::MuteLabelZh() const {
    if (!mute_synced_) return "待同步";
    return muted_ ? "已静音" : "未静音";
}

bool PhaseBDisplay::Init() {
    if (panel_ == nullptr || panel_->lv_display() == nullptr) {
        return false;
    }
    DisplayLockGuard lock;
    if (!lock) return false;
    BuildUiLocked();
    return true;
}

void PhaseBDisplay::BuildUiLocked() {
    lv_obj_t* screen = lv_screen_active();
    const lv_font_t* font = ActiveFont();
    const lv_font_t* small_font = &lv_font_montserrat_14;

    lv_obj_set_scrollbar_mode(screen, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_dir(screen, LV_DIR_NONE);
    lv_obj_set_style_bg_color(screen, lv_color_hex(kPaperBg), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(screen, ScreenClickCb, LV_EVENT_CLICKED, this);

    bg_ = lv_obj_create(screen);
    lv_obj_set_size(bg_, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(bg_, 0, 0);
    lv_obj_set_style_radius(bg_, 0, 0);
    lv_obj_set_style_bg_color(bg_, lv_color_hex(kPaperBg), 0);
    lv_obj_set_style_bg_opa(bg_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bg_, 0, 0);
    lv_obj_set_style_pad_all(bg_, 0, 0);
    lv_obj_remove_flag(bg_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(bg_, LV_OBJ_FLAG_CLICKABLE);

    // Top 44 px status bar
    top_bar_ = lv_obj_create(screen);
    lv_obj_set_size(top_bar_, LV_HOR_RES, 44);
    lv_obj_set_pos(top_bar_, 0, 0);
    lv_obj_set_style_radius(top_bar_, 0, 0);
    lv_obj_set_style_bg_color(top_bar_, lv_color_hex(kPaperBg), 0);
    lv_obj_set_style_bg_opa(top_bar_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(top_bar_, 1, 0);
    lv_obj_set_style_border_side(top_bar_, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(top_bar_, lv_color_hex(kDarkInk), 0);
    lv_obj_set_style_pad_all(top_bar_, 0, 0);
    lv_obj_remove_flag(top_bar_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(top_bar_, LV_OBJ_FLAG_CLICKABLE);

    link_dot_ = lv_label_create(top_bar_);
    lv_obj_set_pos(link_dot_, 6, 10);
    lv_obj_set_style_text_font(link_dot_, font, 0);
    lv_label_set_text(link_dot_, "●");

    brand_label_ = lv_label_create(top_bar_);
    lv_obj_set_pos(brand_label_, 30, 10);
    lv_obj_set_width(brand_label_, 108);
    lv_obj_set_style_text_font(brand_label_, font, 0);
    lv_obj_set_style_text_color(brand_label_, lv_color_hex(kDarkInk), 0);
    lv_label_set_text(brand_label_, "Home Mate");

    link_state_ = lv_label_create(top_bar_);
    lv_obj_set_pos(link_state_, 140, 10);
    lv_obj_set_width(link_state_, 52);
    lv_obj_set_style_text_font(link_state_, font, 0);
    lv_label_set_text(link_state_, "离线");

    for (lv_obj_t* obj : {link_dot_, brand_label_, link_state_}) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(obj, BrandClickCb, LV_EVENT_CLICKED, this);
    }

    mute_label_ = lv_label_create(top_bar_);
    lv_obj_set_pos(mute_label_, 300, 10);
    lv_obj_set_width(mute_label_, 90);
    lv_obj_set_style_text_align(mute_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(mute_label_, font, 0);
    lv_obj_set_style_text_color(mute_label_, lv_color_hex(kDarkInk), 0);
    lv_label_set_text(mute_label_, "待同步");
    lv_obj_add_flag(mute_label_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(mute_label_, 18);
    lv_obj_add_event_cb(mute_label_, MuteClickCb, LV_EVENT_CLICKED, this);

    time_label_ = lv_label_create(top_bar_);
    lv_obj_set_pos(time_label_, 400, 10);
    lv_obj_set_width(time_label_, 72);
    lv_obj_set_style_text_font(time_label_, font, 0);
    lv_obj_set_style_text_color(time_label_, lv_color_hex(kMutedInk), 0);
    lv_obj_set_style_text_align(time_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(time_label_, "--:--");

    // Log lines (shared across A/B/C/D views)
    for (int i = 0; i < 8; ++i) {
        log_labels_[i] = lv_label_create(screen);
        lv_obj_set_pos(log_labels_[i], 72, 44 + i * 33);
        lv_obj_set_size(log_labels_[i], 328, 33);
        lv_label_set_long_mode(log_labels_[i], LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(log_labels_[i], font, 0);
        lv_obj_set_style_text_color(log_labels_[i], lv_color_hex(kDarkInk), 0);
        lv_label_set_text(log_labels_[i], "");
    }

    // View A left metric rail
    static const char* const kAMetrics[3] = {"状态", "内存", "帧"};
    for (int i = 0; i < 3; ++i) {
        a_metric_titles_[i] = lv_label_create(screen);
        lv_obj_set_pos(a_metric_titles_[i], 4, 58 + i * 77);
        lv_obj_set_width(a_metric_titles_[i], 60);
        lv_obj_set_style_text_align(a_metric_titles_[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(a_metric_titles_[i], font, 0);
        lv_obj_set_style_text_color(a_metric_titles_[i], lv_color_hex(kMutedInk), 0);
        lv_label_set_text(a_metric_titles_[i], kAMetrics[i]);

        a_metric_values_[i] = lv_label_create(screen);
        lv_obj_set_pos(a_metric_values_[i], 4, 78 + i * 77);
        lv_obj_set_width(a_metric_values_[i], 60);
        lv_obj_set_style_text_align(a_metric_values_[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(a_metric_values_[i], i == 2 ? small_font : font, 0);
        lv_obj_set_style_text_color(a_metric_values_[i], lv_color_hex(kDarkInk), 0);
        lv_label_set_long_mode(a_metric_values_[i], LV_LABEL_LONG_CLIP);
        lv_label_set_text(a_metric_values_[i], "--");
    }

    a_sep_ = lv_obj_create(screen);
    lv_obj_set_pos(a_sep_, 68, 44);
    lv_obj_set_size(a_sep_, 1, 231);
    lv_obj_set_style_bg_color(a_sep_, lv_color_hex(kRuleColor), 0);
    lv_obj_set_style_bg_opa(a_sep_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(a_sep_, 0, 0);
    lv_obj_remove_flag(a_sep_, LV_OBJ_FLAG_CLICKABLE);

    for (int i = 0; i < 3; ++i) {
        a_hlines_[i] = lv_obj_create(screen);
        lv_obj_set_pos(a_hlines_[i], 0, 121 + i * 77);
        lv_obj_set_size(a_hlines_[i], 68, 1);
        lv_obj_set_style_bg_color(a_hlines_[i], lv_color_hex(kRuleColor), 0);
        lv_obj_set_style_bg_opa(a_hlines_[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(a_hlines_[i], 0, 0);
        lv_obj_remove_flag(a_hlines_[i], LV_OBJ_FLAG_CLICKABLE);
    }

    baseline_ = lv_obj_create(screen);
    lv_obj_set_pos(baseline_, 0, 276);
    lv_obj_set_size(baseline_, LV_HOR_RES, 1);
    lv_obj_set_style_bg_color(baseline_, lv_color_hex(kRuleColor), 0);
    lv_obj_set_style_bg_opa(baseline_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(baseline_, 0, 0);
    lv_obj_remove_flag(baseline_, LV_OBJ_FLAG_CLICKABLE);

    // View B 3x2 status cards
    static const char* const kCardTitles[6] = {"状态", "静音", "音量", "RSSI", "SRAM", "音频帧"};
    for (int i = 0; i < 6; ++i) {
        const int col = i % 3;
        const int row = i / 3;
        cards_[i] = lv_obj_create(screen);
        lv_obj_set_pos(cards_[i], 8 + col * 156, 44 + row * 66);
        lv_obj_set_size(cards_[i], 152, 62);
        lv_obj_set_style_radius(cards_[i], 0, 0);
        lv_obj_set_style_bg_color(cards_[i], lv_color_hex(kCardBg), 0);
        lv_obj_set_style_bg_opa(cards_[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(cards_[i], 1, 0);
        lv_obj_set_style_border_color(cards_[i], lv_color_hex(kDarkInk), 0);
        lv_obj_set_style_pad_all(cards_[i], 4, 0);
        lv_obj_remove_flag(cards_[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(cards_[i], LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t* title = lv_label_create(cards_[i]);
        lv_obj_set_pos(title, 0, 0);
        lv_obj_set_style_text_font(title, font, 0);
        lv_obj_set_style_text_color(title, lv_color_hex(kMutedInk), 0);
        lv_label_set_text(title, kCardTitles[i]);

        card_values_[i] = lv_label_create(cards_[i]);
        lv_obj_set_pos(card_values_[i], 0, 26);
        lv_obj_set_width(card_values_[i], 140);
        lv_label_set_long_mode(card_values_[i], LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(card_values_[i], font, 0);
        lv_obj_set_style_text_color(card_values_[i], lv_color_hex(kDarkInk), 0);
        lv_label_set_text(card_values_[i], "--");
    }

    // View C debug line
    debug_line_ = lv_label_create(screen);
    lv_obj_set_pos(debug_line_, 8, 288);
    lv_obj_set_width(debug_line_, LV_HOR_RES - 16);
    lv_obj_set_style_text_font(debug_line_, small_font, 0);
    lv_obj_set_style_text_color(debug_line_, lv_color_hex(kMutedInk), 0);
    lv_label_set_text(debug_line_, "");

    // View A bottom dino strip (44 px)
    dino_root_ = lv_obj_create(screen);
    lv_obj_set_pos(dino_root_, 0, 273);
    lv_obj_set_size(dino_root_, LV_HOR_RES, 47);
    lv_obj_set_style_bg_opa(dino_root_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(dino_root_, 0, 0);
    lv_obj_set_style_pad_all(dino_root_, 0, 0);
    lv_obj_remove_flag(dino_root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(dino_root_, LV_OBJ_FLAG_CLICKABLE);

    dino_sprite_ = lv_image_create(dino_root_);
    lv_image_set_src(dino_sprite_, &chrome_dino_idle_dsc);
    lv_image_set_scale(dino_sprite_, 186);
    lv_obj_set_pos(dino_sprite_, 18, 9);
    lv_obj_set_style_image_recolor(dino_sprite_, lv_color_hex(kDarkInk), 0);
    lv_obj_set_style_image_recolor_opa(dino_sprite_, LV_OPA_COVER, 0);

    dino_cactus_ = lv_image_create(dino_root_);
    lv_image_set_src(dino_cactus_, &chrome_cactus_small_dsc);
    lv_image_set_scale(dino_cactus_, 210);
    lv_obj_set_pos(dino_cactus_, 480, 18);
    lv_obj_set_style_image_recolor(dino_cactus_, lv_color_hex(kDarkInk), 0);
    lv_obj_set_style_image_recolor_opa(dino_cactus_, LV_OPA_COVER, 0);

    // View D 480x150 interactive dino game
    game_view_ = lv_obj_create(screen);
    lv_obj_set_pos(game_view_, 0, 170);
    lv_obj_set_size(game_view_, LV_HOR_RES, 150);
    lv_obj_set_style_bg_opa(game_view_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(game_view_, 0, 0);
    lv_obj_set_style_pad_all(game_view_, 0, 0);
    lv_obj_remove_flag(game_view_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(game_view_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(game_view_, GameTapCb, LV_EVENT_CLICKED, this);

    game_ground_a_ = lv_image_create(game_view_);
    lv_image_set_src(game_ground_a_, &chrome_ground_dsc);
    lv_obj_set_pos(game_ground_a_, 0, 127);
    lv_obj_set_style_image_recolor(game_ground_a_, lv_color_hex(kMutedInk), 0);
    lv_obj_set_style_image_recolor_opa(game_ground_a_, LV_OPA_COVER, 0);

    game_dino_ = lv_image_create(game_view_);
    lv_image_set_src(game_dino_, &chrome_dino_idle_dsc);
    lv_obj_set_pos(game_dino_, 50, 80);
    lv_obj_set_style_image_recolor(game_dino_, lv_color_hex(kDarkInk), 0);
    lv_obj_set_style_image_recolor_opa(game_dino_, LV_OPA_COVER, 0);

    game_cactus_ = lv_image_create(game_view_);
    lv_image_set_src(game_cactus_, &chrome_cactus_small_dsc);
    lv_obj_set_pos(game_cactus_, 480, 92);
    lv_obj_set_style_image_recolor(game_cactus_, lv_color_hex(kDarkInk), 0);
    lv_obj_set_style_image_recolor_opa(game_cactus_, LV_OPA_COVER, 0);

    game_score_ = lv_label_create(game_view_);
    lv_obj_set_pos(game_score_, 8, 8);
    lv_obj_set_style_text_font(game_score_, small_font, 0);
    lv_obj_set_style_text_color(game_score_, lv_color_hex(kMutedInk), 0);
    lv_label_set_text(game_score_, "00000");

    // Bottom-right Hermes A8 avatar (clickable mute toggle)
    avatar_ = lv_image_create(screen);
    lv_image_set_src(avatar_, &hermes_face_64x72_dsc);
    lv_obj_set_pos(avatar_, 408, 204);
    lv_obj_set_size(avatar_, 64, 72);
    lv_obj_set_style_image_recolor(avatar_, lv_color_hex(kDarkInk), 0);
    lv_obj_set_style_image_recolor_opa(avatar_, LV_OPA_COVER, 0);
    lv_obj_add_flag(avatar_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(avatar_, MuteClickCb, LV_EVENT_CLICKED, this);

    // Bottom 44 px subtitle bar (hidden when idle)
    subtitle_bar_ = lv_obj_create(screen);
    lv_obj_set_size(subtitle_bar_, LV_HOR_RES, 44);
    lv_obj_align(subtitle_bar_, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_radius(subtitle_bar_, 0, 0);
    lv_obj_set_style_bg_color(subtitle_bar_, lv_color_hex(kDarkInk), 0);
    lv_obj_set_style_bg_opa(subtitle_bar_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(subtitle_bar_, 0, 0);
    lv_obj_set_style_pad_all(subtitle_bar_, 4, 0);
    lv_obj_remove_flag(subtitle_bar_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(subtitle_bar_, LV_OBJ_FLAG_HIDDEN);

    subtitle_label_ = lv_label_create(subtitle_bar_);
    lv_obj_set_width(subtitle_label_, LV_HOR_RES - 24);
    lv_label_set_long_mode(subtitle_label_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(subtitle_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(subtitle_label_, font, 0);
    lv_obj_set_style_text_color(subtitle_label_, lv_color_hex(kPaperBg), 0);
    lv_label_set_text(subtitle_label_, "");
    lv_obj_center(subtitle_label_);

    // Full-screen DisplayImage overlay (hidden by default)
    preview_overlay_ = lv_obj_create(screen);
    lv_obj_set_pos(preview_overlay_, 0, 0);
    lv_obj_set_size(preview_overlay_, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_style_radius(preview_overlay_, 0, 0);
    lv_obj_set_style_bg_color(preview_overlay_, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(preview_overlay_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(preview_overlay_, 0, 0);
    lv_obj_set_style_pad_all(preview_overlay_, 0, 0);
    lv_obj_remove_flag(preview_overlay_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(preview_overlay_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(preview_overlay_, MediaTapCb, LV_EVENT_CLICKED, this);
    lv_obj_add_flag(preview_overlay_, LV_OBJ_FLAG_HIDDEN);

    preview_img_ = lv_image_create(preview_overlay_);
    lv_obj_center(preview_img_);
    lv_obj_add_flag(preview_img_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(preview_img_, MediaTapCb, LV_EVENT_CLICKED, this);

    ApplyViewLayoutLocked();
    UpdateLinkVisualLocked(true);
    UpdateTelemetryLocked();

    phase_b_timer_ = lv_timer_create(PhaseBTickCb, 250, this);
    a_dino_timer_ = lv_timer_create(ADinoTickCb, 80, this);
    game_timer_ = lv_timer_create(GameTickCb, 30, this);
    type_timer_ = lv_timer_create(TypewriterTickCb, 90, this);
}

void PhaseBDisplay::ApplyFontsLocked() {
    const lv_font_t* font = ActiveFont();
    auto set = [font](lv_obj_t* obj) {
        if (obj != nullptr) lv_obj_set_style_text_font(obj, font, 0);
    };
    set(link_dot_);
    set(brand_label_);
    set(link_state_);
    set(mute_label_);
    set(time_label_);
    set(subtitle_label_);
    for (auto* l : log_labels_) set(l);
    for (auto* t : a_metric_titles_) set(t);
    set(a_metric_values_[0]);
    set(a_metric_values_[1]);
    for (auto* c : cards_) {
        if (c == nullptr) continue;
        const uint32_t n = lv_obj_get_child_count(c);
        for (uint32_t i = 0; i < n; ++i) {
            set(lv_obj_get_child(c, static_cast<int32_t>(i)));
        }
    }
}

void PhaseBDisplay::InstallCbinFont(const void* cbin_data) {
    if (cbin_data == nullptr) return;
    DisplayLockGuard lock;
    if (!lock) return;
    lv_font_t* next = cbin_font_create(const_cast<uint8_t*>(static_cast<const uint8_t*>(cbin_data)));
    if (next == nullptr) {
        ESP_LOGW(kTag, "cbin_font_create failed; keeping built-in Montserrat");
        return;
    }
    lv_font_t* old = cbin_font_;
    cbin_font_ = next;
    ApplyFontsLocked();
    if (old != nullptr) {
        cbin_font_delete(old);
    }
    ESP_LOGI(kTag, "Installed mmap CJK cbin font");
}

void PhaseBDisplay::ApplyViewLayoutLocked() {
    const bool is_a = (view_ == View::kA);
    const bool is_b = (view_ == View::kB);
    const bool is_c = (view_ == View::kC);
    const bool is_d = (view_ == View::kD);

    for (int i = 0; i < 6; ++i) {
        if (is_b) lv_obj_remove_flag(cards_[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(cards_[i], LV_OBJ_FLAG_HIDDEN);
    }
    for (int i = 0; i < 3; ++i) {
        if (is_a) {
            lv_obj_remove_flag(a_metric_titles_[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(a_metric_values_[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(a_hlines_[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(a_metric_titles_[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(a_metric_values_[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(a_hlines_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (is_a) lv_obj_remove_flag(a_sep_, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(a_sep_, LV_OBJ_FLAG_HIDDEN);

    if (is_c) lv_obj_remove_flag(debug_line_, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(debug_line_, LV_OBJ_FLAG_HIDDEN);

    if (is_d) {
        lv_obj_remove_flag(game_view_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(baseline_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(avatar_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(game_view_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(baseline_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(avatar_, LV_OBJ_FLAG_HIDDEN);
        if (is_c) {
            lv_obj_set_pos(avatar_, 416, 212);
            lv_obj_set_size(avatar_, 56, 64);
            lv_image_set_scale(avatar_, 224);
        } else {
            lv_obj_set_pos(avatar_, 408, 204);
            lv_obj_set_size(avatar_, 64, 72);
            lv_image_set_scale(avatar_, 256);
        }
    }

    if (is_a) lv_obj_remove_flag(dino_root_, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(dino_root_, LV_OBJ_FLAG_HIDDEN);

    const int count = is_d ? 3 : (is_c ? 8 : (is_b ? 3 : 7));
    const int y0 = is_b ? 180 : 44;
    const int line_h = is_c ? 27 : (is_b ? 31 : 33);
    const int width = is_c ? 400 : 328;
    const int x0 = is_a ? 72 : 8;
    for (int i = 0; i < 8; ++i) {
        if (i < count) {
            lv_obj_set_pos(log_labels_[i], x0, y0 + i * line_h);
            lv_obj_set_size(log_labels_[i], width, line_h);
            lv_obj_remove_flag(log_labels_[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(log_labels_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void PhaseBDisplay::StartDotBreathingLocked() {
    if (dot_breathing_ || link_dot_ == nullptr) return;
    dot_breathing_ = true;
    lv_anim_del(link_dot_, nullptr);
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, link_dot_);
    lv_anim_set_exec_cb(&anim, [](void* var, int32_t value) {
        lv_obj_set_style_opa(static_cast<lv_obj_t*>(var), static_cast<lv_opa_t>(value), 0);
    });
    lv_anim_set_values(&anim, 70, 255);
    lv_anim_set_duration(&anim, 1400);
    lv_anim_set_playback_duration(&anim, 1400);
    lv_anim_set_repeat_count(&anim, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&anim);
}

void PhaseBDisplay::StopDotBreathingLocked() {
    if (!dot_breathing_) return;
    dot_breathing_ = false;
    if (link_dot_ != nullptr) {
        lv_anim_del(link_dot_, nullptr);
        lv_obj_set_style_opa(link_dot_, LV_OPA_COVER, 0);
    }
}

void PhaseBDisplay::UpdateLinkVisualLocked(bool force) {
    if (!force && link_initialized_) return;
    link_initialized_ = true;
    if (ServerLinkDotBreathing(link_visual_)) StartDotBreathingLocked();
    else StopDotBreathingLocked();
    lv_obj_set_style_text_color(link_dot_, lv_color_hex(ServerLinkDotColor(link_visual_)), 0);
    lv_label_set_text(link_state_, ServerLinkText(link_visual_));
    lv_obj_set_style_text_color(link_state_, lv_color_hex(ServerLinkTextColor(link_visual_)), 0);
    lv_obj_set_style_opa(avatar_, ServerLinkAvatarOpacity(link_visual_, muted_), 0);
    lv_label_set_text(mute_label_, MuteLabelZh());
}

void PhaseBDisplay::UpdateTelemetryLocked() {
    time_t now = std::time(nullptr);
    struct tm tm_buf = {};
    localtime_r(&now, &tm_buf);
    if (tm_buf.tm_year + 1900 >= 2024) {
        char tb[8];
        std::strftime(tb, sizeof(tb), "%H:%M", &tm_buf);
        lv_label_set_text(time_label_, tb);
    }

    char mem[16], frames[24], vol[16], rssi[16], dbg[96];
    std::snprintf(mem, sizeof(mem), "%uK", static_cast<unsigned>(telemetry_.free_sram_kb));
    std::snprintf(frames, sizeof(frames), "%u", static_cast<unsigned>(telemetry_.uplink_chunks));
    std::snprintf(vol, sizeof(vol), "%d", telemetry_.volume_pct);
    std::snprintf(rssi, sizeof(rssi), "%d", telemetry_.wifi_rssi);
    if (telemetry_.has_battery) {
        std::snprintf(dbg, sizeof(dbg), "R %d  S %uK  TX %u  RX %u  BAT %u%%%s  %s",
                      telemetry_.wifi_rssi, static_cast<unsigned>(telemetry_.free_sram_kb),
                      static_cast<unsigned>(telemetry_.uplink_chunks),
                      static_cast<unsigned>(telemetry_.playback_chunks),
                      static_cast<unsigned>(telemetry_.battery_pct),
                      telemetry_.charging ? "+" : "",
                      telemetry_.full_duplex ? "FULL" : "HALF");
    } else {
        std::snprintf(dbg, sizeof(dbg), "R %d  S %uK  TX %u  RX %u  %s",
                      telemetry_.wifi_rssi, static_cast<unsigned>(telemetry_.free_sram_kb),
                      static_cast<unsigned>(telemetry_.uplink_chunks),
                      static_cast<unsigned>(telemetry_.playback_chunks),
                      telemetry_.full_duplex ? "FULL" : "HALF");
    }

    lv_label_set_text(a_metric_values_[0], StateLabelZh());
    lv_label_set_text(a_metric_values_[1], mem);
    lv_label_set_text(a_metric_values_[2], frames);

    if (view_ == View::kB) {
        const char* vals[6] = {StateLabelZh(), MuteLabelZh(), vol, rssi, mem, frames};
        for (int i = 0; i < 6; ++i) {
            lv_label_set_text(card_values_[i], vals[i]);
        }
    }
    if (view_ == View::kC) {
        lv_label_set_text(debug_line_, dbg);
    }
}

void PhaseBDisplay::UpdateLogsLocked() {
    const size_t n = UiLog::GetInstance().Snapshot(log_snap_, 8);
    char buf[128];
    for (int i = 0; i < 8; ++i) {
        if (static_cast<size_t>(i) < n) {
            const UiLogLine& l = log_snap_[i];
            if (l.repeat > 0) {
                std::snprintf(buf, sizeof(buf), "[%s] %s x%u", l.tag, l.text,
                              static_cast<unsigned>(l.repeat + 1));
            } else {
                std::snprintf(buf, sizeof(buf), "[%s] %s", l.tag, l.text);
            }
            lv_label_set_text(log_labels_[i], buf);
        } else {
            lv_label_set_text(log_labels_[i], "");
        }
    }
}

void PhaseBDisplay::SetAssistantState(const std::string& state) {
    DisplayLockGuard lock;
    if (!lock) return;
    assistant_state_ = state;
    UpdateTelemetryLocked();
}

void PhaseBDisplay::SetSubtitle(const std::string& text) {
    DisplayLockGuard lock;
    if (!lock) return;
    subtitle_full_ = text;
    subtitle_pos_ = 0;
    subtitle_hold_ticks_ = 28;
    if (!text.empty() && !media_active_) {
        lv_label_set_text(subtitle_label_, "");
        lv_obj_remove_flag(subtitle_bar_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(subtitle_bar_);
    }
}

void PhaseBDisplay::ClearSubtitle() {
    DisplayLockGuard lock;
    if (!lock) return;
    subtitle_full_.clear();
    subtitle_pos_ = 0;
    subtitle_hold_ticks_ = 0;
    lv_label_set_text(subtitle_label_, "");
    lv_obj_add_flag(subtitle_bar_, LV_OBJ_FLAG_HIDDEN);
}

void PhaseBDisplay::SetLinkVisual(ServerLinkVisual visual) {
    DisplayLockGuard lock;
    if (!lock) return;
    link_visual_ = visual;
    UpdateLinkVisualLocked(true);
}

void PhaseBDisplay::SetMuteState(bool muted, bool synced) {
    DisplayLockGuard lock;
    if (!lock) return;
    muted_ = muted;
    mute_synced_ = synced;
    UpdateLinkVisualLocked(true);
    UpdateTelemetryLocked();
}

void PhaseBDisplay::SetTimeMs(uint64_t ts_ms) {
    struct timeval tv = {};
    tv.tv_sec = static_cast<time_t>(ts_ms / 1000ULL);
    tv.tv_usec = static_cast<suseconds_t>((ts_ms % 1000ULL) * 1000ULL);
    settimeofday(&tv, nullptr);
}

void PhaseBDisplay::SetTelemetry(const DisplayTelemetry& telemetry) {
    DisplayLockGuard lock;
    if (!lock) return;
    telemetry_ = telemetry;
}

bool PhaseBDisplay::ShowDisplayImage(const uint8_t* data, size_t len, uint32_t duration_ms) {
    // Hardening gate: validate size & header dimensions BEFORE PSRAM allocation or decode.
    const ValidatedImage meta = ValidateDisplayImage(data, len);
    if (!meta.ok) {
        ESP_LOGW(kTag, "Rejected DisplayImage: %s", meta.error ? meta.error : "invalid");
        return false;
    }

    // Decode Baseline JPEG (tjpgd) OUTSIDE DisplayLockGuard so LVGL UI rendering is
    // never frozen during JPEG decompression. PNG uses LVGL's patched lodepng allocator
    // and therefore decodes under DisplayLockGuard below.
    DecodedRgb565Image decoded;
    const char* dec_err = nullptr;
    if (meta.format == ImageFormat::kJpegBaseline) {
        if (!DecodeJpegToRgb565Unlocked(data, len, meta, &decoded, &dec_err)) {
            ESP_LOGW(kTag, "Rejected DisplayImage JPEG decode (%ux%u, %u B): %s",
                     static_cast<unsigned>(meta.width), static_cast<unsigned>(meta.height),
                     static_cast<unsigned>(len), dec_err ? dec_err : "decode failed");
            return false;
        }
    }

    DisplayLockGuard lock;
    if (!lock) {
        if (decoded.rgb565_buf != nullptr) {
            heap_caps_free(decoded.rgb565_buf);
        }
        return false;
    }

    if (meta.format == ImageFormat::kPng) {
        if (!DecodePngToRgb565Locked(data, len, meta, &decoded, &dec_err)) {
            ESP_LOGW(kTag, "Rejected DisplayImage PNG decode (%ux%u, %u B): %s",
                     static_cast<unsigned>(meta.width), static_cast<unsigned>(meta.height),
                     static_cast<unsigned>(len), dec_err ? dec_err : "decode failed");
            return false;
        }
    }

    DismissMediaLocked();

    std::memset(&media_dsc_, 0, sizeof(media_dsc_));
    media_dsc_.header.magic = LV_IMAGE_HEADER_MAGIC;
    media_dsc_.header.cf = LV_COLOR_FORMAT_RGB565;
    media_dsc_.header.w = decoded.width;
    media_dsc_.header.h = decoded.height;
    media_dsc_.header.stride = decoded.width * 2U;
    media_dsc_.data = decoded.rgb565_buf;
    media_dsc_.data_size = decoded.byte_size;

    media_buf_ = decoded.rgb565_buf;
    media_active_ = true;

    const uint32_t scale =
        ComputeContainImageScale(LV_HOR_RES, LV_VER_RES, decoded.width, decoded.height);
    lv_image_set_src(preview_img_, &media_dsc_);
    lv_image_set_scale(preview_img_, scale);  // contain without cropping or extreme upscale
    lv_obj_center(preview_img_);
    lv_obj_remove_flag(preview_overlay_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(preview_overlay_);

    const uint32_t clamped_ms = std::clamp<uint32_t>(duration_ms, 500, 60000);
    media_timer_ = lv_timer_create(MediaTimerCb, clamped_ms, this);
    if (media_timer_ != nullptr) {
        lv_timer_set_repeat_count(media_timer_, 1);  // one-shot auto-dismiss
    }
    ESP_LOGI(kTag, "Showing DisplayImage %ux%u (%u B -> %u B RGB565) for %u ms (psram_free=%lu KB)",
             static_cast<unsigned>(decoded.width), static_cast<unsigned>(decoded.height),
             static_cast<unsigned>(len), static_cast<unsigned>(decoded.byte_size),
             static_cast<unsigned>(clamped_ms),
             static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    return true;
}

void PhaseBDisplay::DismissDisplayImage() {
    DisplayLockGuard lock;
    if (!lock) return;
    DismissMediaLocked();
}

void PhaseBDisplay::DismissMediaLocked() {
    const bool was_active = media_active_ || (media_buf_ != nullptr);
    if (media_timer_ != nullptr) {
        lv_timer_delete(media_timer_);
        media_timer_ = nullptr;
    }
    media_active_ = false;
    if (preview_img_ != nullptr) {
        lv_image_set_src(preview_img_, nullptr);
    }
    // Drop decoded bitmap from LVGL cache immediately so PSRAM is reclaimed and
    // reusing &media_dsc_ for the next DisplayImage never serves stale pixels.
    lv_image_cache_drop(&media_dsc_);
    if (preview_overlay_ != nullptr) {
        lv_obj_add_flag(preview_overlay_, LV_OBJ_FLAG_HIDDEN);
    }
    if (media_buf_ != nullptr) {
        heap_caps_free(media_buf_);
        media_buf_ = nullptr;
    }
    std::memset(&media_dsc_, 0, sizeof(media_dsc_));
    if (was_active) {
        ESP_LOGI(kTag, "Dismissed DisplayImage (psram_free=%lu KB)",
                 static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    }
}

bool PhaseBDisplay::SetRotated180(bool rotated) {
    DisplayLockGuard lock;
    if (!lock || panel_ == nullptr || panel_->lv_display() == nullptr) {
        return false;
    }
    const lv_display_rotation_t target =
        rotated ? LV_DISPLAY_ROTATION_180 : LV_DISPLAY_ROTATION_0;
    if (lv_display_get_rotation(panel_->lv_display()) == target) {
        return false;
    }
    lv_display_set_rotation(panel_->lv_display(), target);
    if (lv_obj_t* scr = lv_screen_active(); scr != nullptr) {
        lv_obj_invalidate(scr);
    }
    return true;
}

void PhaseBDisplay::StartRotationTimer(uint32_t period_ms, std::function<void()> cb) {
    DisplayLockGuard lock;
    if (!lock) return;
    rotation_cb_ = std::move(cb);
    if (rotation_timer_ != nullptr) {
        lv_timer_delete(rotation_timer_);
        rotation_timer_ = nullptr;
    }
    if (rotation_cb_) {
        rotation_timer_ = lv_timer_create(RotationTimerCb, period_ms, this);
    }
}

void PhaseBDisplay::BrandClickCb(lv_event_t* e) {
    auto* self = static_cast<PhaseBDisplay*>(lv_event_get_user_data(e));
    if (self == nullptr || IsInTouchBootGuard()) return;
    self->view_ = static_cast<View>((static_cast<uint8_t>(self->view_) + 1) % 4);
    self->ApplyViewLayoutLocked();
    self->UpdateTelemetryLocked();
}

void PhaseBDisplay::MuteClickCb(lv_event_t* e) {
    auto* self = static_cast<PhaseBDisplay*>(lv_event_get_user_data(e));
    if (self == nullptr || IsInTouchBootGuard()) return;
    if (self->on_mute_toggle_) {
        self->on_mute_toggle_();
    }
}

void PhaseBDisplay::ScreenClickCb(lv_event_t* e) {
    auto* self = static_cast<PhaseBDisplay*>(lv_event_get_user_data(e));
    if (self == nullptr || IsInTouchBootGuard() || self->media_active_) return;
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) {
        lv_obj_t* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
        if (lv_obj_has_flag(target, LV_OBJ_FLAG_CLICKABLE)) return;
    }
    if (self->on_action_tap_) {
        self->on_action_tap_();
    }
}

void PhaseBDisplay::GameTapCb(lv_event_t* e) {
    auto* self = static_cast<PhaseBDisplay*>(lv_event_get_user_data(e));
    if (self == nullptr || self->view_ != View::kD || self->game_jumping_) return;
    self->game_jumping_ = true;
    self->game_vy_ = -10;
}

void PhaseBDisplay::MediaTapCb(lv_event_t* e) {
    auto* self = static_cast<PhaseBDisplay*>(lv_event_get_user_data(e));
    if (self != nullptr) {
        self->DismissMediaLocked();
    }
}

void PhaseBDisplay::MediaTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<PhaseBDisplay*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->media_timer_ = nullptr;  // auto-deleted by LVGL after repeat_count==1
        self->DismissMediaLocked();
    }
}

void PhaseBDisplay::PhaseBTickCb(lv_timer_t* timer) {
    auto* self = static_cast<PhaseBDisplay*>(lv_timer_get_user_data(timer));
    if (self == nullptr || self->media_active_) return;
    self->UpdateTelemetryLocked();
    self->UpdateLogsLocked();
}

void PhaseBDisplay::ADinoTickCb(lv_timer_t* timer) {
    auto* self = static_cast<PhaseBDisplay*>(lv_timer_get_user_data(timer));
    if (self == nullptr || self->view_ != View::kA || self->media_active_) return;
    const bool sub_vis = !lv_obj_has_flag(self->subtitle_bar_, LV_OBJ_FLAG_HIDDEN);
    if (sub_vis) {
        lv_obj_add_flag(self->dino_root_, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_remove_flag(self->dino_root_, LV_OBJ_FLAG_HIDDEN);
    self->dino_legs_ = !self->dino_legs_;
    lv_image_set_src(self->dino_sprite_,
                     self->dino_legs_ ? &chrome_dino_run1_dsc : &chrome_dino_run2_dsc);
    self->dino_cactus_x_ -= 5;
    if (self->dino_cactus_x_ < -24) self->dino_cactus_x_ = 480;
    lv_obj_set_x(self->dino_cactus_, self->dino_cactus_x_);
}

void PhaseBDisplay::GameTickCb(lv_timer_t* timer) {
    auto* self = static_cast<PhaseBDisplay*>(lv_timer_get_user_data(timer));
    if (self == nullptr || self->view_ != View::kD || self->media_active_) return;
    self->game_cactus_x_ -= 6;
    if (self->game_cactus_x_ < -30) {
        self->game_cactus_x_ = 480;
        self->game_large_cactus_ = !self->game_large_cactus_;
        lv_image_set_src(self->game_cactus_,
                         self->game_large_cactus_ ? &chrome_cactus_large_dsc
                                                  : &chrome_cactus_small_dsc);
        lv_obj_set_y(self->game_cactus_, self->game_large_cactus_ ? 77 : 92);
    }
    lv_obj_set_x(self->game_cactus_, self->game_cactus_x_);
    ++self->game_score_val_;
    if (self->game_frame_ % 3 == 0) {
        char score[16];
        std::snprintf(score, sizeof(score), "%05u", static_cast<unsigned>(self->game_score_val_));
        lv_label_set_text(self->game_score_, score);
        lv_image_set_src(self->game_dino_,
                         ((self->game_frame_ / 3) % 2) ? &chrome_dino_run2_dsc
                                                       : &chrome_dino_run1_dsc);
    }
    ++self->game_frame_;
    if (self->game_jumping_) {
        self->game_dino_y_ += self->game_vy_;
        self->game_vy_ += 1;
        if (self->game_dino_y_ >= 80) {
            self->game_dino_y_ = 80;
            self->game_vy_ = 0;
            self->game_jumping_ = false;
        }
        lv_obj_set_y(self->game_dino_, self->game_dino_y_);
    }
}

void PhaseBDisplay::TypewriterTickCb(lv_timer_t* timer) {
    auto* self = static_cast<PhaseBDisplay*>(lv_timer_get_user_data(timer));
    if (self == nullptr || self->subtitle_full_.empty()) return;
    if (self->subtitle_pos_ < self->subtitle_full_.size()) {
        self->subtitle_pos_ = NextUtf8Boundary(self->subtitle_full_, self->subtitle_pos_);
        const std::string slice = self->subtitle_full_.substr(0, self->subtitle_pos_);
        lv_label_set_text(self->subtitle_label_, slice.c_str());
    } else if (self->assistant_state_ != "speaking") {
        if (self->subtitle_hold_ticks_ > 0) {
            --self->subtitle_hold_ticks_;
        } else {
            self->subtitle_full_.clear();
            lv_obj_add_flag(self->subtitle_bar_, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void PhaseBDisplay::RotationTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<PhaseBDisplay*>(lv_timer_get_user_data(timer));
    if (self != nullptr && self->rotation_cb_) {
        self->rotation_cb_();
    }
}

}  // namespace hm
