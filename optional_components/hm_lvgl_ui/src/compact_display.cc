// SPDX-License-Identifier: AGPL-3.0-only
// Tier 2 (CONFIG_HM_UI_COMPACT): Adaptive 240x240 CubeBox companion screen.

#include "compact_display.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <src/misc/cache/instance/lv_image_cache.h>

#include "cbin_font.h"
#include "display_image_decoder.h"
#include "display_image_rgb565.h"
#include "protocol/image_validator.h"

namespace hm {

namespace {
constexpr const char* kTag = "HM_COMPACT_UI";
constexpr uint32_t kBgPine = 0x173E35;
constexpr uint32_t kFaceMint = 0xDAF4E7;
constexpr uint32_t kFaceHappy = 0xC3F1D7;
constexpr uint32_t kCardWhite = 0xF4F7F2;
constexpr uint32_t kBrandGreen = 0x90D9B5;
constexpr uint32_t kMuteAmber = 0xFFC48F;
constexpr uint32_t kMuteMint = 0xBBE7CF;

lv_obj_t* MakeFeature(lv_obj_t* parent, int x, int y, int w, int h) {
    lv_obj_t* obj = lv_obj_create(parent);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_radius(obj, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(kBgPine), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}
}  // namespace

CompactDisplay::CompactDisplay(SpiLcdPanel* panel) : panel_(panel) {}

CompactDisplay::~CompactDisplay() {
    DisplayLockGuard lock;
    if (lock) {
        DismissMediaLocked();
        if (toast_timer_) lv_timer_delete(toast_timer_);
        if (cbin_font_) cbin_font_delete(cbin_font_);
    }
}

const lv_font_t* CompactDisplay::ActiveFont() const {
    return (cbin_font_ != nullptr) ? cbin_font_ : &lv_font_montserrat_14;
}

bool CompactDisplay::Init() {
    if (panel_ == nullptr || panel_->lv_display() == nullptr) {
        return false;
    }
    DisplayLockGuard lock;
    if (!lock) return false;
    BuildUiLocked();
    return true;
}

void CompactDisplay::BuildUiLocked() {
    lv_obj_t* screen = lv_screen_active();
    const int w = panel_->width();
    const int h = panel_->height();

    lv_obj_set_scrollbar_mode(screen, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_color(screen, lv_color_hex(kBgPine), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    top_status_ = lv_label_create(screen);
    lv_obj_set_width(top_status_, w - 16);
    lv_obj_set_style_text_align(top_status_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(top_status_, lv_color_hex(0xE5F5EB), 0);
    lv_label_set_text(top_status_, "离线");
    lv_obj_align(top_status_, LV_ALIGN_TOP_MID, 0, 8);

    brand_ = lv_label_create(screen);
    lv_label_set_text(brand_, "HOME MATE");
    lv_obj_set_style_text_font(brand_, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(brand_, lv_color_hex(kBrandGreen), 0);
    lv_obj_align(brand_, LV_ALIGN_TOP_MID, 0, 34);

    // Center face pill proportional to screen size (exact 106x90 on 240x240)
    const int fw = std::min(106, w * 45 / 100);
    const int fh = std::min(90, h * 38 / 100);
    face_ = lv_obj_create(screen);
    lv_obj_set_size(face_, fw, fh);
    lv_obj_align(face_, LV_ALIGN_TOP_MID, 0, h * 26 / 100);
    lv_obj_set_style_radius(face_, 30, 0);
    lv_obj_set_style_bg_color(face_, lv_color_hex(kFaceMint), 0);
    lv_obj_set_style_bg_opa(face_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(face_, 0, 0);
    lv_obj_set_style_pad_all(face_, 0, 0);
    lv_obj_remove_flag(face_, LV_OBJ_FLAG_SCROLLABLE);

    left_eye_ = MakeFeature(face_, fw * 27 / 100, fh * 30 / 100, 11, 17);
    right_eye_ = MakeFeature(face_, fw * 62 / 100, fh * 30 / 100, 11, 17);
    mouth_ = MakeFeature(face_, fw * 40 / 100, fh * 65 / 100, 22, 5);

    mute_label_ = lv_label_create(screen);
    lv_obj_set_width(mute_label_, w - 24);
    lv_obj_set_style_text_align(mute_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(mute_label_, lv_color_hex(kMuteMint), 0);
    lv_label_set_text(mute_label_, "待同步");
    lv_obj_align(mute_label_, LV_ALIGN_TOP_MID, 0, h * 65 / 100);

    subtitle_card_ = lv_obj_create(screen);
    lv_obj_set_size(subtitle_card_, w - 20, 45);
    lv_obj_align(subtitle_card_, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_radius(subtitle_card_, 12, 0);
    lv_obj_set_style_bg_color(subtitle_card_, lv_color_hex(kCardWhite), 0);
    lv_obj_set_style_bg_opa(subtitle_card_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(subtitle_card_, 0, 0);
    lv_obj_set_style_pad_all(subtitle_card_, 4, 0);
    lv_obj_remove_flag(subtitle_card_, LV_OBJ_FLAG_SCROLLABLE);

    subtitle_label_ = lv_label_create(subtitle_card_);
    lv_obj_set_size(subtitle_label_, w - 32, 37);
    lv_label_set_long_mode(subtitle_label_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(subtitle_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(subtitle_label_, lv_color_hex(kBgPine), 0);
    lv_label_set_text(subtitle_label_, "你好，我是桌面伙伴");
    lv_obj_center(subtitle_label_);

    toast_label_ = lv_label_create(screen);
    lv_obj_set_style_bg_color(toast_label_, lv_color_hex(0x0E2822), 0);
    lv_obj_set_style_bg_opa(toast_label_, LV_OPA_90, 0);
    lv_obj_set_style_text_color(toast_label_, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_pad_hor(toast_label_, 10, 0);
    lv_obj_set_style_pad_ver(toast_label_, 4, 0);
    lv_obj_set_style_radius(toast_label_, 8, 0);
    lv_obj_align(toast_label_, LV_ALIGN_TOP_MID, 0, 8);
    lv_obj_add_flag(toast_label_, LV_OBJ_FLAG_HIDDEN);

    preview_overlay_ = lv_obj_create(screen);
    lv_obj_set_pos(preview_overlay_, 0, 0);
    lv_obj_set_size(preview_overlay_, w, h);
    lv_obj_set_style_bg_color(preview_overlay_, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(preview_overlay_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(preview_overlay_, 0, 0);
    lv_obj_set_style_pad_all(preview_overlay_, 0, 0);
    lv_obj_remove_flag(preview_overlay_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(preview_overlay_, LV_OBJ_FLAG_HIDDEN);

    preview_img_ = lv_image_create(preview_overlay_);
    lv_obj_center(preview_img_);

    ApplyFontsLocked();
}

void CompactDisplay::ApplyFontsLocked() {
    const lv_font_t* f = ActiveFont();
    lv_obj_set_style_text_font(top_status_, f, 0);
    lv_obj_set_style_text_font(mute_label_, f, 0);
    lv_obj_set_style_text_font(subtitle_label_, f, 0);
    lv_obj_set_style_text_font(toast_label_, f, 0);
}

void CompactDisplay::InstallCbinFont(const void* cbin_data) {
    if (cbin_data == nullptr) return;
    DisplayLockGuard lock;
    if (!lock) return;
    lv_font_t* next = cbin_font_create(const_cast<uint8_t*>(static_cast<const uint8_t*>(cbin_data)));
    if (next == nullptr) return;
    lv_font_t* old = cbin_font_;
    cbin_font_ = next;
    ApplyFontsLocked();
    if (old != nullptr) cbin_font_delete(old);
}

void CompactDisplay::SetAssistantState(const std::string& state) {
    DisplayLockGuard lock;
    if (!lock || face_ == nullptr) return;
    const bool speaking = (state == "speaking");
    const bool listening = (state == "listening" || state == "wake");
    const bool sleepy = (state == "muted" || state == "error");
    lv_obj_set_height(left_eye_, sleepy ? 5 : 17);
    lv_obj_set_height(right_eye_, sleepy ? 5 : 17);
    lv_obj_set_size(mouth_, speaking ? 13 : 22, speaking ? 12 : 5);
    lv_obj_set_style_bg_color(face_, lv_color_hex(listening ? kFaceHappy : kFaceMint), 0);
}

void CompactDisplay::SetSubtitle(const std::string& text) {
    DisplayLockGuard lock;
    if (!lock || subtitle_label_ == nullptr || text.empty()) return;
    lv_label_set_text(subtitle_label_, text.c_str());
}

void CompactDisplay::ClearSubtitle() {
    DisplayLockGuard lock;
    if (!lock || subtitle_label_ == nullptr) return;
    lv_label_set_text(subtitle_label_, "");
}

void CompactDisplay::UpdateTopStatusLocked() {
    if (top_status_ == nullptr) return;
    if (telemetry_.has_battery) {
        char buf[40];
        std::snprintf(buf, sizeof(buf), "%s · %u%%%s", ServerLinkText(link_visual_),
                      static_cast<unsigned>(telemetry_.battery_pct),
                      telemetry_.charging ? "+" : "");
        lv_label_set_text(top_status_, buf);
    } else {
        lv_label_set_text(top_status_, ServerLinkText(link_visual_));
    }
}

void CompactDisplay::SetLinkVisual(ServerLinkVisual visual) {
    DisplayLockGuard lock;
    if (!lock || top_status_ == nullptr) return;
    link_visual_ = visual;
    UpdateTopStatusLocked();
}

void CompactDisplay::SetTelemetry(const DisplayTelemetry& telemetry) {
    DisplayLockGuard lock;
    if (!lock) return;
    const bool battery_changed = (telemetry_.has_battery != telemetry.has_battery) ||
                                 (telemetry_.battery_pct != telemetry.battery_pct) ||
                                 (telemetry_.charging != telemetry.charging);
    telemetry_ = telemetry;
    if (battery_changed) {
        UpdateTopStatusLocked();
    }
}

void CompactDisplay::SetMuteState(bool muted, bool synced) {
    DisplayLockGuard lock;
    if (!lock || mute_label_ == nullptr) return;
    const char* txt = !synced ? "待同步" : (muted ? "麦克风已静音" : "麦克风已开启");
    lv_label_set_text(mute_label_, txt);
    lv_obj_set_style_text_color(mute_label_, lv_color_hex(muted ? kMuteAmber : kMuteMint), 0);
}

void CompactDisplay::ShowNotification(const std::string& text) {
    DisplayLockGuard lock;
    if (!lock || toast_label_ == nullptr) return;
    lv_label_set_text(toast_label_, text.c_str());
    lv_obj_remove_flag(toast_label_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(toast_label_);
    if (toast_timer_ != nullptr) {
        lv_timer_delete(toast_timer_);
        toast_timer_ = nullptr;
    }
    toast_timer_ = lv_timer_create(ToastTimerCb, 2000, this);
    if (toast_timer_ != nullptr) lv_timer_set_repeat_count(toast_timer_, 1);
}

bool CompactDisplay::ShowDisplayImage(const uint8_t* data, size_t len, uint32_t duration_ms) {
    const ValidatedImage meta = ValidateDisplayImage(data, len);
    if (!meta.ok) {
        ESP_LOGW(kTag, "Rejected DisplayImage: %s", meta.error ? meta.error : "invalid");
        return false;
    }

    // Decode Baseline JPEG (tjpgd) OUTSIDE DisplayLockGuard so LVGL rendering is not blocked.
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
    const uint32_t scale =
        ComputeContainImageScale(panel_->width(), panel_->height(), decoded.width, decoded.height);
    lv_image_set_src(preview_img_, &media_dsc_);
    lv_image_set_scale(preview_img_, scale);
    lv_obj_center(preview_img_);
    lv_obj_remove_flag(preview_overlay_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(preview_overlay_);

    const uint32_t clamped_ms = std::clamp<uint32_t>(duration_ms, 500, 60000);
    media_timer_ = lv_timer_create(MediaTimerCb, clamped_ms, this);
    if (media_timer_ != nullptr) lv_timer_set_repeat_count(media_timer_, 1);
    return true;
}

void CompactDisplay::DismissDisplayImage() {
    DisplayLockGuard lock;
    if (!lock) return;
    DismissMediaLocked();
}

void CompactDisplay::DismissMediaLocked() {
    if (media_timer_ != nullptr) {
        lv_timer_delete(media_timer_);
        media_timer_ = nullptr;
    }
    if (preview_img_ != nullptr) lv_image_set_src(preview_img_, nullptr);
    lv_image_cache_drop(&media_dsc_);
    if (preview_overlay_ != nullptr) lv_obj_add_flag(preview_overlay_, LV_OBJ_FLAG_HIDDEN);
    if (media_buf_ != nullptr) {
        heap_caps_free(media_buf_);
        media_buf_ = nullptr;
    }
    std::memset(&media_dsc_, 0, sizeof(media_dsc_));
}

void CompactDisplay::MediaTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<CompactDisplay*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->media_timer_ = nullptr;
        self->DismissMediaLocked();
    }
}

void CompactDisplay::ToastTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<CompactDisplay*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->toast_timer_ = nullptr;
        if (self->toast_label_ != nullptr) {
            lv_obj_add_flag(self->toast_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

}  // namespace hm
