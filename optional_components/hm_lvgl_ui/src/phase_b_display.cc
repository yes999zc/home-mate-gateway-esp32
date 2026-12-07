// SPDX-License-Identifier: AGPL-3.0-only
// Tier 1 (CONFIG_HM_UI_LANDSCAPE_35): 480x320 Five-Screen XiaoRui-chan Phase B UI Shell.
// Enforces: zero lv_refr_now in callbacks, zero DisplayLockGuard in esp_timer or audio tasks,
// strict PSRAM single-active-screen/single-pose eviction, and cross-screen media/shutter overlay.

#include "phase_b_display.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <src/misc/cache/instance/lv_image_cache.h>
#include <sys/time.h>

#include "cbin_font.h"
#include "display_image_decoder.h"
#include "display_image_rgb565.h"
#include "protocol/image_validator.h"
#include "touch_ft6336.h"

extern "C" {
extern const uint8_t _binary_s1_bg_jpg_start[];
extern const uint8_t _binary_s1_bg_jpg_end[];
extern const uint8_t _binary_s2_bg_jpg_start[];
extern const uint8_t _binary_s2_bg_jpg_end[];

extern const uint8_t _binary_s1_pose_idle_png_start[];
extern const uint8_t _binary_s1_pose_idle_png_end[];
extern const uint8_t _binary_s1_pose_speak_png_start[];
extern const uint8_t _binary_s1_pose_speak_png_end[];
extern const uint8_t _binary_s1_pose_music_think_png_start[];
extern const uint8_t _binary_s1_pose_music_think_png_end[];
extern const uint8_t _binary_s1_pose_sleep_png_start[];
extern const uint8_t _binary_s1_pose_sleep_png_end[];

extern const uint8_t _binary_s1_diff_blink_png_start[];
extern const uint8_t _binary_s1_diff_blink_png_end[];
extern const uint8_t _binary_s1_diff_listen_png_start[];
extern const uint8_t _binary_s1_diff_listen_png_end[];
extern const uint8_t _binary_s1_diff_mouth_mid_png_start[];
extern const uint8_t _binary_s1_diff_mouth_mid_png_end[];
extern const uint8_t _binary_s1_diff_mouth_wide_png_start[];
extern const uint8_t _binary_s1_diff_mouth_wide_png_end[];
extern const uint8_t _binary_s1_diff_blush_png_start[];
extern const uint8_t _binary_s1_diff_blush_png_end[];
extern const uint8_t _binary_s1_diff_dizzy_png_start[];
extern const uint8_t _binary_s1_diff_dizzy_png_end[];
extern const uint8_t _binary_s1_diff_wink_png_start[];
extern const uint8_t _binary_s1_diff_wink_png_end[];

extern const uint8_t _binary_s2_pose_idle_png_start[];
extern const uint8_t _binary_s2_pose_idle_png_end[];
extern const uint8_t _binary_s2_pose_speak_png_start[];
extern const uint8_t _binary_s2_pose_speak_png_end[];
extern const uint8_t _binary_s2_pose_music_think_png_start[];
extern const uint8_t _binary_s2_pose_music_think_png_end[];
extern const uint8_t _binary_s2_pose_sleep_png_start[];
extern const uint8_t _binary_s2_pose_sleep_png_end[];

extern const uint8_t _binary_s2_diff_blink_png_start[];
extern const uint8_t _binary_s2_diff_blink_png_end[];
extern const uint8_t _binary_s2_diff_mouth_mid_png_start[];
extern const uint8_t _binary_s2_diff_mouth_mid_png_end[];
extern const uint8_t _binary_s2_diff_mouth_wide_png_start[];
extern const uint8_t _binary_s2_diff_mouth_wide_png_end[];
extern const uint8_t _binary_s2_diff_wink_png_start[];
extern const uint8_t _binary_s2_diff_wink_png_end[];

extern const uint8_t _binary_s5_game_icon_png_start[];
extern const uint8_t _binary_s5_game_icon_png_end[];
extern const uint8_t _binary_ic_mic_on_png_start[];
extern const uint8_t _binary_ic_mic_on_png_end[];
extern const uint8_t _binary_ic_mic_off_png_start[];
extern const uint8_t _binary_ic_mic_off_png_end[];
extern const uint8_t _binary_ic_mic_on_cyan_png_start[];
extern const uint8_t _binary_ic_mic_on_cyan_png_end[];
extern const uint8_t _binary_ic_mic_on_ink_png_start[];
extern const uint8_t _binary_ic_mic_on_ink_png_end[];
extern const uint8_t _binary_ic_wave_png_start[];
extern const uint8_t _binary_ic_wave_png_end[];
extern const uint8_t _binary_ic_music_png_start[];
extern const uint8_t _binary_ic_music_png_end[];
extern const uint8_t _binary_ic_heart_png_start[];
extern const uint8_t _binary_ic_heart_png_end[];
extern const uint8_t _binary_ic_sparkle_png_start[];
extern const uint8_t _binary_ic_sparkle_png_end[];
extern const uint8_t _binary_ic_diag_png_start[];
extern const uint8_t _binary_ic_diag_png_end[];
extern const uint8_t _binary_ic_wx_sun_png_start[];
extern const uint8_t _binary_ic_wx_sun_png_end[];
extern const uint8_t _binary_ic_wx_cloud_png_start[];
extern const uint8_t _binary_ic_wx_cloud_png_end[];
extern const uint8_t _binary_ic_wx_rain_png_start[];
extern const uint8_t _binary_ic_wx_rain_png_end[];
extern const uint8_t _binary_ic_wx_snow_png_start[];
extern const uint8_t _binary_ic_wx_snow_png_end[];
}

namespace hm {

namespace {
constexpr const char* kTag = "HM_PHASE_B";

struct EmbeddedAssetEntry {
    const char* name;
    const uint8_t* start;
    const uint8_t* end;
};

#define HM_EMBED_ENTRY(fname, sym) \
    { fname, _binary_##sym##_start, _binary_##sym##_end }

constexpr EmbeddedAssetEntry kEmbeddedAssets[] = {
    HM_EMBED_ENTRY("s1_bg.jpg", s1_bg_jpg),
    HM_EMBED_ENTRY("s2_bg.jpg", s2_bg_jpg),
    HM_EMBED_ENTRY("s1_pose_idle.png", s1_pose_idle_png),
    HM_EMBED_ENTRY("s1_pose_speak.png", s1_pose_speak_png),
    HM_EMBED_ENTRY("s1_pose_music_think.png", s1_pose_music_think_png),
    HM_EMBED_ENTRY("s1_pose_sleep.png", s1_pose_sleep_png),
    HM_EMBED_ENTRY("s1_diff_blink.png", s1_diff_blink_png),
    HM_EMBED_ENTRY("s1_diff_listen.png", s1_diff_listen_png),
    HM_EMBED_ENTRY("s1_diff_mouth_mid.png", s1_diff_mouth_mid_png),
    HM_EMBED_ENTRY("s1_diff_mouth_wide.png", s1_diff_mouth_wide_png),
    HM_EMBED_ENTRY("s1_diff_blush.png", s1_diff_blush_png),
    HM_EMBED_ENTRY("s1_diff_dizzy.png", s1_diff_dizzy_png),
    HM_EMBED_ENTRY("s1_diff_wink.png", s1_diff_wink_png),
    HM_EMBED_ENTRY("s2_pose_idle.png", s2_pose_idle_png),
    HM_EMBED_ENTRY("s2_pose_speak.png", s2_pose_speak_png),
    HM_EMBED_ENTRY("s2_pose_music_think.png", s2_pose_music_think_png),
    HM_EMBED_ENTRY("s2_pose_sleep.png", s2_pose_sleep_png),
    HM_EMBED_ENTRY("s2_diff_blink.png", s2_diff_blink_png),
    HM_EMBED_ENTRY("s2_diff_mouth_mid.png", s2_diff_mouth_mid_png),
    HM_EMBED_ENTRY("s2_diff_mouth_wide.png", s2_diff_mouth_wide_png),
    HM_EMBED_ENTRY("s2_diff_wink.png", s2_diff_wink_png),
    HM_EMBED_ENTRY("s5_game_icon.png", s5_game_icon_png),
    HM_EMBED_ENTRY("ic_mic_on.png", ic_mic_on_png),
    HM_EMBED_ENTRY("ic_mic_off.png", ic_mic_off_png),
    HM_EMBED_ENTRY("ic_mic_on_cyan.png", ic_mic_on_cyan_png),
    HM_EMBED_ENTRY("ic_mic_on_ink.png", ic_mic_on_ink_png),
    HM_EMBED_ENTRY("ic_wave.png", ic_wave_png),
    HM_EMBED_ENTRY("ic_music.png", ic_music_png),
    HM_EMBED_ENTRY("ic_heart.png", ic_heart_png),
    HM_EMBED_ENTRY("ic_sparkle.png", ic_sparkle_png),
    HM_EMBED_ENTRY("ic_diag.png", ic_diag_png),
    HM_EMBED_ENTRY("ic_wx_sun.png", ic_wx_sun_png),
    HM_EMBED_ENTRY("ic_wx_cloud.png", ic_wx_cloud_png),
    HM_EMBED_ENTRY("ic_wx_rain.png", ic_wx_rain_png),
    HM_EMBED_ENTRY("ic_wx_snow.png", ic_wx_snow_png),
};

#undef HM_EMBED_ENTRY

size_t NextUtf8Boundary(const std::string& s, size_t pos) {
    if (pos >= s.size()) return s.size();
    const unsigned char c = static_cast<unsigned char>(s[pos]);
    size_t step = 1;
    if ((c & 0xE0) == 0xC0) step = 2;
    else if ((c & 0xF0) == 0xE0) step = 3;
    else if ((c & 0xF8) == 0xF0) step = 4;
    return std::min(s.size(), pos + step);
}

std::unique_ptr<PhaseBView> CreateViewForPage(FiveScreenPage page) {
    switch (page) {
        case FiveScreenPage::kAnimeTheater:
            return CreateAnimeTheaterView();
        case FiveScreenPage::kAnimePop:
            return CreateAnimePopView();
        case FiveScreenPage::kPaperClock:
            return CreatePaperClockView();
        case FiveScreenPage::kCyberDeck:
            return CreateCyberDeckView();
        case FiveScreenPage::kArcadeLab:
            return CreateArcadeLabView();
        default:
            return CreateAnimeTheaterView();
    }
}

}  // namespace

PhaseBDisplay::PhaseBDisplay(SpiLcdPanel* panel) : panel_(panel) {}

PhaseBDisplay::~PhaseBDisplay() {
    DisplayLockGuard lock;
    if (lock) {
        if (touch_indev_ != nullptr) {
            lv_indev_remove_event_cb_with_user_data(touch_indev_, IndevEventCb, this);
            touch_indev_ = nullptr;
        }
        if (active_view_) {
            active_view_->OnHide();
            active_view_.reset();
        }
        DismissMediaLocked();
        HideShutterNoticeLocked();
        HideToastLocked();
        if (ui_tick_timer_) lv_timer_delete(ui_tick_timer_);
        if (slow_tick_timer_) lv_timer_delete(slow_tick_timer_);
        if (rotation_timer_) lv_timer_delete(rotation_timer_);
        if (cbin_font_) cbin_font_delete(cbin_font_);
    }
}

uint64_t PhaseBDisplay::NowMs() {
    const int64_t us = esp_timer_get_time();
    return (us > 0) ? static_cast<uint64_t>(us / 1000LL) : 0ULL;
}

const lv_font_t* PhaseBDisplay::ActiveFont() const {
    return (cbin_font_ != nullptr) ? cbin_font_ : &lv_font_montserrat_14;
}

bool PhaseBDisplay::ResolveAsset(const char* filename,
                                 const void** out_ptr,
                                 size_t* out_size) const {
    if (filename == nullptr || out_ptr == nullptr || out_size == nullptr) {
        return false;
    }
    *out_ptr = nullptr;
    *out_size = 0;
    if (asset_resolver_) {
        const std::string key = std::string("ui/") + filename;
        const void* ptr = nullptr;
        size_t sz = 0;
        if (asset_resolver_(key, &ptr, &sz) && ptr != nullptr && sz > 0) {
            *out_ptr = ptr;
            *out_size = sz;
            return true;
        }
    }
    for (const auto& entry : kEmbeddedAssets) {
        if (std::strcmp(entry.name, filename) == 0) {
            if (entry.start != nullptr && entry.end > entry.start) {
                *out_ptr = entry.start;
                *out_size = static_cast<size_t>(entry.end - entry.start);
                return true;
            }
            return false;
        }
    }
    return false;
}

bool PhaseBDisplay::IsInTouchBootGuard() const {
    return hm::IsInTouchBootGuard();
}

void PhaseBDisplay::NotifyTouchActivity() {
    if (on_touch_activity_) {
        on_touch_activity_();
    }
}

void PhaseBDisplay::RequestMuteToggle() {
    if (on_mute_toggle_) {
        on_mute_toggle_();
    }
}

void PhaseBDisplay::RequestCameraCapture() {
    if (on_camera_capture_pressed_) {
        on_camera_capture_pressed_();
    }
}

void PhaseBDisplay::RequestBrightnessCycle() {
    if (on_brightness_cycle_) {
        on_brightness_cycle_();
    }
}

void PhaseBDisplay::RequestVolumeStep(int delta) {
    if (on_volume_step_) {
        on_volume_step_(delta);
    }
}

void PhaseBDisplay::RequestCameraFlipToggle(bool flipped) {
    if (on_camera_flip_toggled_) {
        on_camera_flip_toggled_(flipped);
    }
}

void PhaseBDisplay::RequestActionTap() {
    if (on_action_tap_) {
        on_action_tap_();
    }
}

void PhaseBDisplay::SetGameImuFlags(bool fast_imu, bool lock_rot) {
    want_fast_imu_.store(fast_imu, std::memory_order_release);
    lock_auto_rotation_.store(lock_rot, std::memory_order_release);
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

    lv_obj_set_scrollbar_mode(screen, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_dir(screen, LV_DIR_NONE);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x0B0E14), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(screen, 0, 0);

    view_host_ = lv_obj_create(screen);
    lv_obj_set_pos(view_host_, 0, 0);
    lv_obj_set_size(view_host_, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_style_radius(view_host_, 0, 0);
    lv_obj_set_style_border_width(view_host_, 0, 0);
    lv_obj_set_style_pad_all(view_host_, 0, 0);
    lv_obj_set_style_bg_opa(view_host_, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(view_host_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(view_host_, LV_OBJ_FLAG_CLICKABLE);

    // Bottom 5-dot navigation indicator bar (clickable: tap any dot to jump directly to that screen)
    dots_bar_ = lv_obj_create(screen);
    lv_obj_set_size(dots_bar_, 190, 24);
    lv_obj_align(dots_bar_, LV_ALIGN_BOTTOM_MID, 0, -2);
    lv_obj_set_ext_click_area(dots_bar_, 6);
    lv_obj_set_style_radius(dots_bar_, 12, 0);
    lv_obj_set_style_bg_color(dots_bar_, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(dots_bar_, LV_OPA_60, 0);
    lv_obj_set_style_border_width(dots_bar_, 0, 0);
    lv_obj_set_style_pad_all(dots_bar_, 0, 0);
    lv_obj_remove_flag(dots_bar_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(dots_bar_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(dots_bar_, DotsBarClickCb, LV_EVENT_CLICKED, this);

    for (uint8_t i = 0; i < kFiveScreenCount; ++i) {
        dots_[i] = lv_obj_create(dots_bar_);
        lv_obj_set_style_radius(dots_[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(dots_[i], 0, 0);
        lv_obj_set_style_pad_all(dots_[i], 0, 0);
        lv_obj_remove_flag(dots_[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(dots_[i], LV_OBJ_FLAG_CLICKABLE);
    }
    UpdateDotsLocked();

    // Cross-screen DisplayImage / ShutterPreview full-screen overlay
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

    preview_caption_ = lv_label_create(preview_overlay_);
    lv_obj_align(preview_caption_, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_bg_color(preview_caption_, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(preview_caption_, LV_OPA_70, 0);
    lv_obj_set_style_text_color(preview_caption_, lv_color_hex(0xF8FAFC), 0);
    lv_obj_set_style_text_font(preview_caption_, font, 0);
    lv_obj_set_style_pad_hor(preview_caption_, 12, 0);
    lv_obj_set_style_pad_ver(preview_caption_, 4, 0);
    lv_obj_set_style_radius(preview_caption_, 10, 0);
    lv_label_set_text(preview_caption_, "");
    lv_obj_add_flag(preview_caption_, LV_OBJ_FLAG_HIDDEN);

    // Cross-screen shutter notice pill
    shutter_pill_ = lv_obj_create(screen);
    lv_obj_set_size(shutter_pill_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_align(shutter_pill_, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_set_style_bg_color(shutter_pill_, lv_color_hex(0x111827), 0);
    lv_obj_set_style_bg_opa(shutter_pill_, LV_OPA_90, 0);
    lv_obj_set_style_border_width(shutter_pill_, 2, 0);
    lv_obj_set_style_border_color(shutter_pill_, lv_color_hex(0xFBBF24), 0);
    lv_obj_set_style_radius(shutter_pill_, 16, 0);
    lv_obj_set_style_pad_hor(shutter_pill_, 14, 0);
    lv_obj_set_style_pad_ver(shutter_pill_, 6, 0);
    lv_obj_remove_flag(shutter_pill_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(shutter_pill_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(shutter_pill_, LV_OBJ_FLAG_HIDDEN);

    shutter_label_ = lv_label_create(shutter_pill_);
    lv_obj_set_style_text_font(shutter_label_, font, 0);
    lv_obj_set_style_text_color(shutter_label_, lv_color_hex(0xFEF3C7), 0);
    lv_label_set_text(shutter_label_, "");

    // Cross-screen transient toast pill
    toast_pill_ = lv_obj_create(screen);
    lv_obj_set_size(toast_pill_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_align(toast_pill_, LV_ALIGN_TOP_MID, 0, 12);
    lv_obj_set_style_bg_color(toast_pill_, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(toast_pill_, LV_OPA_90, 0);
    lv_obj_set_style_border_width(toast_pill_, 1, 0);
    lv_obj_set_style_border_color(toast_pill_, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_radius(toast_pill_, 14, 0);
    lv_obj_set_style_pad_hor(toast_pill_, 12, 0);
    lv_obj_set_style_pad_ver(toast_pill_, 5, 0);
    lv_obj_remove_flag(toast_pill_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(toast_pill_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(toast_pill_, LV_OBJ_FLAG_HIDDEN);

    toast_label_ = lv_label_create(toast_pill_);
    lv_obj_set_style_text_font(toast_label_, font, 0);
    lv_obj_set_style_text_color(toast_label_, lv_color_hex(0xF8FAFC), 0);
    lv_label_set_text(toast_label_, "");

    EnsureIndevHookLocked();

    init_ms_ = NowMs();
    ui_tick_timer_ = lv_timer_create(UiTickCb, 33, this);
    slow_tick_timer_ = lv_timer_create(SlowTickCb, 500, this);
}

void PhaseBDisplay::EnsureIndevHookLocked() {
    if (touch_indev_ != nullptr) {
        return;
    }
    lv_indev_t* d = lv_indev_get_next(nullptr);
    while (d != nullptr) {
        if (lv_indev_get_type(d) == LV_INDEV_TYPE_POINTER) {
            touch_indev_ = d;
            lv_indev_add_event_cb(touch_indev_, IndevEventCb, LV_EVENT_ALL, this);
            break;
        }
        d = lv_indev_get_next(d);
    }
}

void PhaseBDisplay::SwitchToPageLocked(FiveScreenPage target, bool notify_callback) {
    if (view_host_ == nullptr) {
        return;
    }
    target = SanitizeFiveScreenPage(static_cast<int32_t>(target));
    const bool same_page = initial_view_built_ && active_view_ && (rendered_page_ == target);
    if (same_page) {
        if (!notify_callback) {
            nav_.RestoreFromNvs(static_cast<uint8_t>(target));
        }
        return;
    }
    if (active_view_) {
        active_view_->OnHide();
        active_view_.reset();
    }
    lv_obj_clean(view_host_);
    SetGameImuFlags(false, false);

    if (!notify_callback) {
        nav_.RestoreFromNvs(static_cast<uint8_t>(target));
    } else if (nav_.page() != target) {
        nav_.SetPage(target, NowMs(), true);
    }
    rendered_page_ = target;
    initial_view_built_ = true;

    active_view_ = CreateViewForPage(target);
    if (active_view_) {
        active_view_->OnShow(view_host_, this, BuildSnapshotLocked());
    }

    UpdateDotsLocked();
    if (dots_bar_ != nullptr) lv_obj_move_foreground(dots_bar_);
    if (shutter_pill_ != nullptr) lv_obj_move_foreground(shutter_pill_);
    if (toast_pill_ != nullptr) lv_obj_move_foreground(toast_pill_);
    if (preview_overlay_ != nullptr && media_active_) {
        lv_obj_move_foreground(preview_overlay_);
    }

    if (notify_callback && on_page_changed_) {
        on_page_changed_(nav_.page_index());
    }
    ESP_LOGI(kTag, "Active page -> %u (%s, psram_free=%lu KB)",
             static_cast<unsigned>(nav_.page_index()), FiveScreenPageName(target),
             static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}

void PhaseBDisplay::UpdateDotsLocked() {
    if (dots_bar_ == nullptr) return;
    const uint8_t active_idx = nav_.page_index();
    const bool light_paper = (nav_.page() == FiveScreenPage::kPaperClock);
    lv_obj_set_style_bg_color(dots_bar_, lv_color_hex(light_paper ? 0xD8D5C6 : 0x0F172A), 0);
    lv_obj_set_style_bg_opa(dots_bar_, light_paper ? LV_OPA_70 : LV_OPA_50, 0);

    const uint32_t active_color = light_paper ? 0x202B2D : 0x38BDF8;
    const uint32_t idle_color = light_paper ? 0x8A8F8D : 0x94A3B8;

    constexpr int32_t kSlotW = 190 / kFiveScreenCount;  // 38 px per dot slot
    for (uint8_t i = 0; i < kFiveScreenCount; ++i) {
        const bool is_active = (i == active_idx);
        const int32_t w = is_active ? 22 : 8;
        const int32_t h = 8;
        const int32_t x = static_cast<int32_t>(i) * kSlotW + (kSlotW - w) / 2;
        lv_obj_set_size(dots_[i], w, h);
        lv_obj_set_pos(dots_[i], x, (24 - h) / 2);
        lv_obj_set_style_bg_color(dots_[i], lv_color_hex(is_active ? active_color : idle_color), 0);
        lv_obj_set_style_bg_opa(dots_[i], is_active ? LV_OPA_COVER : LV_OPA_60, 0);
    }
}

void PhaseBDisplay::ApplyFontsLocked() {
    const lv_font_t* font = ActiveFont();
    if (preview_caption_ != nullptr) lv_obj_set_style_text_font(preview_caption_, font, 0);
    if (shutter_label_ != nullptr) lv_obj_set_style_text_font(shutter_label_, font, 0);
    if (toast_label_ != nullptr) lv_obj_set_style_text_font(toast_label_, font, 0);
    if (active_view_) {
        active_view_->OnFontChanged(font);
    }
}

PhaseBStateSnapshot PhaseBDisplay::BuildSnapshotLocked() {
    PhaseBStateSnapshot s;
    s.now_ms = NowMs();
    s.assistant_state = assistant_state_;
    s.link_visual = link_visual_;
    s.muted = muted_;
    s.mute_synced = mute_synced_;
    s.telemetry = telemetry_;
    s.camera_ready = camera_ready_;
    s.camera_flipped = camera_flipped_;
    s.camera_sensor_name = camera_sensor_name_;
    s.brightness_pct = brightness_pct_;
    s.backlight_dimmed = backlight_dimmed_;
    s.volume_pct = volume_pct_;
    s.audio_bands = audio_snap_.bands;
    s.audio_energy = audio_snap_.overall_energy;
    s.audio_from_playback = audio_snap_.from_playback;
    s.subtitle_visible = subtitle_visible_;
    s.subtitle_active = !subtitle_full_.empty();
    s.rotated_180 = rotated_180_;
    s.weather = weather_;
    return s;
}

void PhaseBDisplay::InstallCbinFont(const void* cbin_data) {
    if (cbin_data == nullptr) return;
    DisplayLockGuard lock;
    if (!lock) return;
    lv_font_t* next =
        cbin_font_create(const_cast<uint8_t*>(static_cast<const uint8_t*>(cbin_data)));
    if (next == nullptr) {
        ESP_LOGW(kTag, "cbin_font_create failed; keeping built-in Montserrat");
        return;
    }
    next->fallback = &lv_font_montserrat_14;
    lv_font_t* old = cbin_font_;
    cbin_font_ = next;
    ApplyFontsLocked();
    if (old != nullptr) {
        cbin_font_delete(old);
    }
    ESP_LOGI(kTag, "Installed mmap CJK cbin font (fallback=montserrat_14)");
}

void PhaseBDisplay::SetAssetResolver(AssetResolverCb resolver) {
    DisplayLockGuard lock;
    if (!lock) return;
    asset_resolver_ = std::move(resolver);
}

void PhaseBDisplay::SetAssistantState(const std::string& state) {
    DisplayLockGuard lock;
    if (!lock) return;
    assistant_state_ = state;
    persona_.SetAssistantState(state);
    if (active_view_) {
        active_view_->OnStateChanged(BuildSnapshotLocked());
    }
}

void PhaseBDisplay::SetSubtitle(const std::string& text) {
    DisplayLockGuard lock;
    if (!lock) return;
    subtitle_full_ = text;
    subtitle_visible_.clear();
    subtitle_pos_ = 0;
    subtitle_hold_ticks_ = 200;  // ~6.6 s hold after typing completes
    if (active_view_) {
        active_view_->OnStateChanged(BuildSnapshotLocked());
    }
}

void PhaseBDisplay::ClearSubtitle() {
    DisplayLockGuard lock;
    if (!lock) return;
    subtitle_full_.clear();
    subtitle_visible_.clear();
    subtitle_pos_ = 0;
    subtitle_hold_ticks_ = 0;
    if (active_view_) {
        active_view_->OnStateChanged(BuildSnapshotLocked());
    }
}

void PhaseBDisplay::SetLinkVisual(ServerLinkVisual visual) {
    DisplayLockGuard lock;
    if (!lock) return;
    link_visual_ = visual;
    if (active_view_) {
        active_view_->OnStateChanged(BuildSnapshotLocked());
    }
}

void PhaseBDisplay::SetMuteState(bool muted, bool synced) {
    DisplayLockGuard lock;
    if (!lock) return;
    muted_ = muted;
    mute_synced_ = synced;
    persona_.SetMuted(muted);
    if (active_view_) {
        active_view_->OnStateChanged(BuildSnapshotLocked());
    }
}

void PhaseBDisplay::SetTimeMs(uint64_t ts_ms) {
    struct timeval tv = {};
    tv.tv_sec = static_cast<time_t>(ts_ms / 1000ULL);
    tv.tv_usec = static_cast<suseconds_t>((ts_ms % 1000ULL) * 1000ULL);
    settimeofday(&tv, nullptr);
}

void PhaseBDisplay::SetWeather(const WeatherData& weather) {
    DisplayLockGuard lock;
    if (!lock) return;
    if (weather_.from_core && !weather.from_core) {
        return;
    }
    weather_ = weather;
    if (active_view_) {
        active_view_->OnStateChanged(BuildSnapshotLocked());
    }
}

void PhaseBDisplay::SetTelemetry(const DisplayTelemetry& telemetry) {
    DisplayLockGuard lock;
    if (!lock) return;
    telemetry_ = telemetry;
    camera_ready_ = telemetry.camera_ready;
    camera_flipped_ = telemetry.camera_flipped;
    brightness_pct_ = telemetry.brightness_pct;
    volume_pct_ = telemetry.volume_pct;
}

void PhaseBDisplay::ShowNotification(const std::string& text) {
    DisplayLockGuard lock;
    if (!lock || toast_pill_ == nullptr || toast_label_ == nullptr) return;
    lv_label_set_text(toast_label_, text.c_str());
    lv_obj_remove_flag(toast_pill_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(toast_pill_);
    if (toast_timer_ != nullptr) {
        lv_timer_delete(toast_timer_);
        toast_timer_ = nullptr;
    }
    toast_timer_ = lv_timer_create(ToastTimerCb, 2000, this);
    if (toast_timer_ != nullptr) {
        lv_timer_set_repeat_count(toast_timer_, 1);
    }
}

void PhaseBDisplay::SetAudioLevels(const std::array<uint8_t, 8>& bands,
                                   uint8_t overall_energy,
                                   bool from_playback) {
    // Wait-free atomic publish; NEVER acquire DisplayLockGuard here.
    audio_atomics_.Store(bands, overall_energy, from_playback);
}

void PhaseBDisplay::ShowShutterPreviewNotice(const std::string& text, uint32_t duration_ms) {
    DisplayLockGuard lock;
    if (!lock || shutter_pill_ == nullptr || shutter_label_ == nullptr) return;
    persona_.TriggerCaptureWink(NowMs(), duration_ms);
    lv_label_set_text(shutter_label_, text.c_str());
    lv_obj_remove_flag(shutter_pill_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(shutter_pill_);
    if (shutter_timer_ != nullptr) {
        lv_timer_delete(shutter_timer_);
        shutter_timer_ = nullptr;
    }
    const uint32_t clamped_ms = std::clamp<uint32_t>(duration_ms, 500, 10000);
    shutter_timer_ = lv_timer_create(ShutterTimerCb, clamped_ms, this);
    if (shutter_timer_ != nullptr) {
        lv_timer_set_repeat_count(shutter_timer_, 1);
    }
}

bool PhaseBDisplay::ShowDisplayImage(const uint8_t* data, size_t len, uint32_t duration_ms) {
    const ValidatedImage meta = ValidateDisplayImage(data, len);
    if (!meta.ok) {
        ESP_LOGW(kTag, "Rejected DisplayImage: %s", meta.error ? meta.error : "invalid");
        return false;
    }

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

    return ShowMediaBufferLocked(decoded.rgb565_buf, decoded.width, decoded.height,
                                 decoded.byte_size, duration_ms, nullptr);
}

void PhaseBDisplay::ShowShutterPreview(const uint8_t* jpeg_data,
                                       size_t jpeg_len,
                                       uint32_t duration_ms) {
    if (jpeg_data == nullptr || jpeg_len == 0) {
        return;
    }
    const ValidatedImage meta = ValidateDisplayImage(jpeg_data, jpeg_len, 2048, 2048);
    if (!meta.ok || meta.format != ImageFormat::kJpegBaseline) {
        ESP_LOGW(kTag, "Rejected ShutterPreview: %s", meta.error ? meta.error : "invalid");
        return;
    }

    DecodedRgb565Image decoded;
    const char* dec_err = nullptr;
    // Decode & downscale 640x480 VGA camera JPEGs directly into <= 480x320 PSRAM buffer
    // outside DisplayLockGuard.
    if (!DecodeJpegToRgb565Unlocked(jpeg_data, jpeg_len, meta, &decoded, &dec_err, 2048, 2048,
                                     kDisplayImageMaxWidth, kDisplayImageMaxHeight)) {
        ESP_LOGW(kTag, "Rejected ShutterPreview JPEG decode (%ux%u, %u B): %s",
                 static_cast<unsigned>(meta.width), static_cast<unsigned>(meta.height),
                 static_cast<unsigned>(jpeg_len), dec_err ? dec_err : "decode failed");
        return;
    }

    DisplayLockGuard lock;
    if (!lock) {
        if (decoded.rgb565_buf != nullptr) {
            heap_caps_free(decoded.rgb565_buf);
        }
        return;
    }
    persona_.TriggerCaptureWink(NowMs(), duration_ms);
    HideShutterNoticeLocked();
    ShowMediaBufferLocked(decoded.rgb565_buf, decoded.width, decoded.height, decoded.byte_size,
                          duration_ms, "小瑞相机快门预览 · 点击关闭");
}

bool PhaseBDisplay::ShowMediaBufferLocked(uint8_t* buf,
                                          uint32_t w,
                                          uint32_t h,
                                          uint32_t byte_size,
                                          uint32_t duration_ms,
                                          const char* caption) {
    DismissMediaLocked();
    if (preview_img_ == nullptr || preview_overlay_ == nullptr) {
        if (buf != nullptr) {
            heap_caps_free(buf);
        }
        return false;
    }

    std::memset(&media_dsc_, 0, sizeof(media_dsc_));
    media_dsc_.header.magic = LV_IMAGE_HEADER_MAGIC;
    media_dsc_.header.cf = LV_COLOR_FORMAT_RGB565;
    media_dsc_.header.w = w;
    media_dsc_.header.h = h;
    media_dsc_.header.stride = w * 2U;
    media_dsc_.data = buf;
    media_dsc_.data_size = byte_size;

    media_buf_ = buf;
    media_active_ = true;

    const uint32_t scale = ComputeContainImageScale(LV_HOR_RES, LV_VER_RES, w, h);
    lv_image_set_src(preview_img_, &media_dsc_);
    lv_image_set_scale(preview_img_, scale);
    lv_obj_center(preview_img_);

    if (preview_caption_ != nullptr) {
        if (caption != nullptr && caption[0] != '\0') {
            lv_label_set_text(preview_caption_, caption);
            lv_obj_remove_flag(preview_caption_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(preview_caption_, LV_OBJ_FLAG_HIDDEN);
        }
    }

    lv_obj_remove_flag(preview_overlay_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(preview_overlay_);

    const uint32_t clamped_ms = std::clamp<uint32_t>(duration_ms, 500, 60000);
    media_timer_ = lv_timer_create(MediaTimerCb, clamped_ms, this);
    if (media_timer_ != nullptr) {
        lv_timer_set_repeat_count(media_timer_, 1);
    }
    ESP_LOGI(kTag, "Showing media overlay %ux%u (%u B RGB565) for %u ms (psram_free=%lu KB)",
             static_cast<unsigned>(w), static_cast<unsigned>(h), static_cast<unsigned>(byte_size),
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
    lv_image_cache_drop(&media_dsc_);
    if (preview_caption_ != nullptr) {
        lv_obj_add_flag(preview_caption_, LV_OBJ_FLAG_HIDDEN);
    }
    if (preview_overlay_ != nullptr) {
        lv_obj_add_flag(preview_overlay_, LV_OBJ_FLAG_HIDDEN);
    }
    if (media_buf_ != nullptr) {
        heap_caps_free(media_buf_);
        media_buf_ = nullptr;
    }
    std::memset(&media_dsc_, 0, sizeof(media_dsc_));
    if (was_active) {
        ESP_LOGI(kTag, "Dismissed media overlay (psram_free=%lu KB)",
                 static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    }
}

void PhaseBDisplay::HideShutterNoticeLocked() {
    if (shutter_timer_ != nullptr) {
        lv_timer_delete(shutter_timer_);
        shutter_timer_ = nullptr;
    }
    if (shutter_pill_ != nullptr) {
        lv_obj_add_flag(shutter_pill_, LV_OBJ_FLAG_HIDDEN);
    }
}

void PhaseBDisplay::HideToastLocked() {
    if (toast_timer_ != nullptr) {
        lv_timer_delete(toast_timer_);
        toast_timer_ = nullptr;
    }
    if (toast_pill_ != nullptr) {
        lv_obj_add_flag(toast_pill_, LV_OBJ_FLAG_HIDDEN);
    }
}

void PhaseBDisplay::SetCameraState(bool ready, bool flipped, const std::string& sensor_name) {
    DisplayLockGuard lock;
    if (!lock) return;
    camera_ready_ = ready;
    camera_flipped_ = flipped;
    camera_sensor_name_ = sensor_name;
    if (active_view_) {
        active_view_->OnStateChanged(BuildSnapshotLocked());
    }
}

void PhaseBDisplay::SetBacklightState(uint8_t brightness_pct, bool dimmed) {
    DisplayLockGuard lock;
    if (!lock) return;
    brightness_pct_ = brightness_pct;
    backlight_dimmed_ = dimmed;
    if (active_view_) {
        active_view_->OnStateChanged(BuildSnapshotLocked());
    }
}

void PhaseBDisplay::SetActivePage(uint8_t page_index) {
    DisplayLockGuard lock;
    if (!lock) return;
    const FiveScreenPage target = SanitizeFiveScreenPage(page_index);
    SwitchToPageLocked(target, false);
}

void PhaseBDisplay::SetVolumePct(int volume_pct) {
    DisplayLockGuard lock;
    if (!lock) return;
    volume_pct_ = std::clamp(volume_pct, 0, 100);
    if (active_view_) {
        active_view_->OnStateChanged(BuildSnapshotLocked());
    }
}

void PhaseBDisplay::OnImuAccelSample(int16_t ax_mg,
                                     int16_t ay_mg,
                                     int16_t az_mg,
                                     bool rotated_180,
                                     uint64_t now_ms) {
    DisplayLockGuard lock;
    if (!lock) return;
    rotated_180_ = rotated_180;
    if (persona_.OnImuAccel(ax_mg, ay_mg, az_mg, now_ms)) {
        if (on_shake_detected_) {
            on_shake_detected_();
        }
    }
    if (active_view_ && !media_active_) {
        active_view_->OnImuSample(ax_mg, ay_mg, az_mg, rotated_180);
    }
}

bool PhaseBDisplay::SetRotated180(bool rotated) {
    DisplayLockGuard lock;
    if (!lock || panel_ == nullptr || panel_->lv_display() == nullptr) {
        return false;
    }
    rotated_180_ = rotated;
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

void PhaseBDisplay::SetRotationTimerPeriodMs(uint32_t period_ms) {
    DisplayLockGuard lock;
    if (!lock || rotation_timer_ == nullptr) return;
    lv_timer_set_period(rotation_timer_, std::clamp<uint32_t>(period_ms, 20, 5000));
}

void PhaseBDisplay::IndevEventCb(lv_event_t* e) {
    auto* self = static_cast<PhaseBDisplay*>(lv_event_get_user_data(e));
    if (self == nullptr) return;
    lv_indev_t* indev = lv_indev_active();
    if (indev == nullptr) return;

    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        self->NotifyTouchActivity();
        lv_indev_get_point(indev, &self->swipe_start_);
        self->swipe_tracking_ = true;
        self->was_swipe_ = false;
    } else if (code == LV_EVENT_PRESS_LOST) {
        self->swipe_tracking_ = false;
        self->was_swipe_ = false;
    } else if (code == LV_EVENT_RELEASED) {
        if (self->swipe_tracking_) {
            self->swipe_tracking_ = false;
            lv_point_t end_pt = self->swipe_start_;
            lv_indev_get_point(indev, &end_pt);
            const int32_t dx = end_pt.x - self->swipe_start_.x;
            const int32_t dy = end_pt.y - self->swipe_start_.y;
            if (!self->media_active_ && !hm::IsInTouchBootGuard() &&
                self->nav_.HandleSwipe(dx, dy, NowMs())) {
                self->was_swipe_ = true;
                self->SwitchToPageLocked(self->nav_.page(), true);
                lv_indev_stop_processing(indev);
                // SwitchToPageLocked deletes active view children and lv_indev_stop_processing
                // suppresses the subsequent LV_EVENT_CLICKED, so clear was_swipe_ immediately
                // to avoid leaving a stale flag if another widget (e.g. dots_bar_) is clicked.
                self->was_swipe_ = false;
            }
        }
    } else if (code == LV_EVENT_CLICKED || code == LV_EVENT_SHORT_CLICKED) {
        if (self->was_swipe_) {
            lv_indev_stop_processing(indev);
            if (code == LV_EVENT_CLICKED) {
                self->was_swipe_ = false;
            }
        }
    }
}

void PhaseBDisplay::DotsBarClickCb(lv_event_t* e) {
    auto* self = static_cast<PhaseBDisplay*>(lv_event_get_user_data(e));
    if (self == nullptr || self->dots_bar_ == nullptr || self->media_active_ ||
        self->was_swipe_ || hm::IsInTouchBootGuard()) {
        return;
    }
    lv_indev_t* indev = lv_indev_active();
    if (indev == nullptr) return;
    lv_point_t pt{0, 0};
    lv_indev_get_point(indev, &pt);
    lv_area_t area{};
    lv_obj_get_coords(self->dots_bar_, &area);
    const int32_t width = std::max<int32_t>(1, area.x2 - area.x1 + 1);
    const int32_t local_x = std::clamp<int32_t>(pt.x - area.x1, 0, width - 1);
    const int32_t idx = std::clamp<int32_t>(
        (local_x * static_cast<int32_t>(kFiveScreenCount)) / width, 0,
        static_cast<int32_t>(kFiveScreenCount) - 1);
    self->NotifyTouchActivity();
    self->SwitchToPageLocked(static_cast<FiveScreenPage>(idx), true);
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
        self->media_timer_ = nullptr;
        self->DismissMediaLocked();
    }
}

void PhaseBDisplay::ShutterTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<PhaseBDisplay*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->shutter_timer_ = nullptr;
        if (self->shutter_pill_ != nullptr) {
            lv_obj_add_flag(self->shutter_pill_, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void PhaseBDisplay::ToastTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<PhaseBDisplay*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->toast_timer_ = nullptr;
        if (self->toast_pill_ != nullptr) {
            lv_obj_add_flag(self->toast_pill_, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void PhaseBDisplay::UiTickCb(lv_timer_t* timer) {
    auto* self = static_cast<PhaseBDisplay*>(lv_timer_get_user_data(timer));
    if (self == nullptr) return;
    self->EnsureIndevHookLocked();

    const uint64_t now_ms = NowMs();
    if (!self->initial_view_built_ && now_ms >= self->init_ms_ &&
        (now_ms - self->init_ms_) >= 1000ULL) {
        self->SwitchToPageLocked(self->nav_.page(), false);
    }
    self->audio_snap_ = self->audio_atomics_.Load();
    self->persona_.SetAudioEnergy(self->audio_snap_.overall_energy);
    self->persona_.Tick(now_ms);
    self->pomodoro_.Tick(now_ms);

    // Advance typewriter subtitle every ~66 ms (every 2nd 33 ms tick)
    if ((++self->type_div_ & 1U) == 0U && !self->subtitle_full_.empty()) {
        if (self->subtitle_pos_ < self->subtitle_full_.size()) {
            self->subtitle_pos_ = NextUtf8Boundary(self->subtitle_full_, self->subtitle_pos_);
            self->subtitle_visible_ = self->subtitle_full_.substr(0, self->subtitle_pos_);
        } else if (self->assistant_state_ != "speaking") {
            if (self->subtitle_hold_ticks_ > 0) {
                --self->subtitle_hold_ticks_;
            } else {
                self->subtitle_full_.clear();
                self->subtitle_visible_.clear();
                self->subtitle_pos_ = 0;
            }
        }
    }

    if (self->active_view_ && !self->media_active_) {
        self->active_view_->OnFastTick(self->BuildSnapshotLocked());
    }
}

void PhaseBDisplay::SlowTickCb(lv_timer_t* timer) {
    auto* self = static_cast<PhaseBDisplay*>(lv_timer_get_user_data(timer));
    if (self == nullptr || !self->active_view_ || self->media_active_) return;
    self->active_view_->OnSlowTick(self->BuildSnapshotLocked());
}

void PhaseBDisplay::RotationTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<PhaseBDisplay*>(lv_timer_get_user_data(timer));
    if (self != nullptr && self->rotation_cb_) {
        self->rotation_cb_();
    }
}

}  // namespace hm
