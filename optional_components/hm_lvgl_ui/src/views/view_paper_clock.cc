// SPDX-License-Identifier: AGPL-3.0-only
// Screen 3: Paper-Ink Minimalist Desk Clock & Focus Screen (tiny ~2 KB vector icons only, zero logs).
// Oversized clock + date/battery/charging + interactive 25-min Pomodoro + lightweight subtitle strip.

#include "phase_b_view.h"

#include <cstdio>
#include <ctime>

namespace hm {

namespace {

constexpr uint32_t kPaperBg = 0xF2EEE1;
constexpr uint32_t kPaperCard = 0xFAF7EE;
constexpr uint32_t kInkDark = 0x202B2D;
constexpr uint32_t kInkMuted = 0x6B7372;
constexpr uint32_t kRuleLine = 0xD8D5C6;
constexpr uint32_t kAccentWarm = 0xB45309;
constexpr uint32_t kAccentRun = 0x0F766E;

const char* WeekdayZh(int wday) {
    static const char* const kDays[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
    if (wday < 0 || wday > 6) return "";
    return kDays[wday];
}

class PaperClockView final : public PhaseBView {
public:
    void OnShow(lv_obj_t* parent, PhaseBViewHost* host, const PhaseBStateSnapshot& snap) override {
        host_ = host;
        root_ = parent;
        const lv_font_t* font = host_->ActiveFont();

        // Warm paper full-screen sheet
        sheet_ = lv_obj_create(root_);
        lv_obj_set_pos(sheet_, 0, 0);
        lv_obj_set_size(sheet_, LV_HOR_RES, LV_VER_RES);
        lv_obj_set_style_radius(sheet_, 0, 0);
        lv_obj_set_style_bg_color(sheet_, lv_color_hex(kPaperBg), 0);
        lv_obj_set_style_bg_opa(sheet_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(sheet_, 0, 0);
        lv_obj_set_style_pad_all(sheet_, 0, 0);
        lv_obj_remove_flag(sheet_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(sheet_, LV_OBJ_FLAG_CLICKABLE);

        // Top hairline status strip: Date + Weather (left) & Clickable Mute Pill + Battery (right)
        date_label_ = lv_label_create(sheet_);
        lv_obj_set_pos(date_label_, 20, 12);
        lv_obj_set_width(date_label_, 210);
        lv_obj_set_style_text_font(date_label_, font, 0);
        lv_obj_set_style_text_color(date_label_, lv_color_hex(kInkMuted), 0);
        lv_label_set_text(date_label_, "纸墨桌钟");

        wx_row_ = lv_obj_create(sheet_);
        lv_obj_set_pos(wx_row_, 228, 9);
        lv_obj_set_size(wx_row_, 78, 24);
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
        lv_obj_set_style_text_font(wx_temp_label_, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(wx_temp_label_, lv_color_hex(kInkDark), 0);
        lv_label_set_text(wx_temp_label_, "");

        mute_btn_ = lv_obj_create(sheet_);
        lv_obj_set_pos(mute_btn_, 312, 6);
        lv_obj_set_size(mute_btn_, 86, 30);
        lv_obj_set_ext_click_area(mute_btn_, 8);
        lv_obj_set_style_radius(mute_btn_, 15, 0);
        lv_obj_set_style_bg_color(mute_btn_, lv_color_hex(kPaperCard), 0);
        lv_obj_set_style_bg_opa(mute_btn_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(mute_btn_, 1, 0);
        lv_obj_set_style_border_color(mute_btn_, lv_color_hex(kRuleLine), 0);
        lv_obj_set_style_pad_all(mute_btn_, 0, 0);
        lv_obj_remove_flag(mute_btn_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(mute_btn_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(mute_btn_, MuteClickCb, LV_EVENT_CLICKED, this);

        mute_icon_img_ = lv_image_create(mute_btn_);
        lv_obj_set_pos(mute_icon_img_, 8, 5);
        lv_obj_remove_flag(mute_icon_img_, LV_OBJ_FLAG_CLICKABLE);

        mute_label_ = lv_label_create(mute_btn_);
        lv_obj_set_pos(mute_label_, 30, 5);
        lv_obj_set_style_text_font(mute_label_, font, 0);
        lv_obj_set_style_text_color(mute_label_, lv_color_hex(kInkDark), 0);
        lv_label_set_text(mute_label_, "开麦");

        status_right_label_ = lv_label_create(sheet_);
        lv_obj_set_pos(status_right_label_, 402, 12);
        lv_obj_set_width(status_right_label_, 58);
        lv_obj_set_style_text_align(status_right_label_, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_font(status_right_label_, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(status_right_label_, lv_color_hex(kInkMuted), 0);
        lv_label_set_text(status_right_label_, "");

        top_rule_ = lv_obj_create(sheet_);
        lv_obj_set_pos(top_rule_, 20, 42);
        lv_obj_set_size(top_rule_, 440, 1);
        lv_obj_set_style_bg_color(top_rule_, lv_color_hex(kRuleLine), 0);
        lv_obj_set_style_bg_opa(top_rule_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(top_rule_, 0, 0);
        lv_obj_remove_flag(top_rule_, LV_OBJ_FLAG_CLICKABLE);

        // Oversized desk clock (HH:MM + :SS) — centered flex row with exact baseline alignment
        clock_row_ = lv_obj_create(sheet_);
        lv_obj_set_pos(clock_row_, 20, 54);
        lv_obj_set_size(clock_row_, 440, 62);
        lv_obj_set_style_bg_opa(clock_row_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(clock_row_, 0, 0);
        lv_obj_set_style_pad_all(clock_row_, 0, 0);
        lv_obj_set_style_pad_column(clock_row_, 6, 0);
        lv_obj_set_flex_flow(clock_row_, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(clock_row_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_remove_flag(clock_row_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(clock_row_, LV_OBJ_FLAG_CLICKABLE);

        clock_hm_label_ = lv_label_create(clock_row_);
        lv_obj_set_style_text_font(clock_hm_label_, &lv_font_montserrat_48, 0);
        lv_obj_set_style_text_color(clock_hm_label_, lv_color_hex(kInkDark), 0);
        lv_label_set_text(clock_hm_label_, "--:--");

        clock_sec_label_ = lv_label_create(clock_row_);
        lv_obj_set_style_text_font(clock_sec_label_, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(clock_sec_label_, lv_color_hex(kInkMuted), 0);
        lv_obj_set_style_pad_bottom(clock_sec_label_, 6, 0);
        lv_label_set_text(clock_sec_label_, ":00");

        // Interactive 25-minute Pomodoro card
        pomo_card_ = lv_obj_create(sheet_);
        lv_obj_set_pos(pomo_card_, 20, 128);
        lv_obj_set_size(pomo_card_, 440, 102);
        lv_obj_set_style_radius(pomo_card_, 12, 0);
        lv_obj_set_style_bg_color(pomo_card_, lv_color_hex(kPaperCard), 0);
        lv_obj_set_style_bg_opa(pomo_card_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(pomo_card_, 1, 0);
        lv_obj_set_style_border_color(pomo_card_, lv_color_hex(kRuleLine), 0);
        lv_obj_set_style_pad_all(pomo_card_, 0, 0);
        lv_obj_remove_flag(pomo_card_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(pomo_card_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(pomo_card_, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(pomo_card_, PomoToggleCb, LV_EVENT_CLICKED, this);

        pomo_tag_label_ = lv_label_create(pomo_card_);
        lv_obj_set_pos(pomo_tag_label_, 18, 16);
        lv_obj_set_style_text_font(pomo_tag_label_, font, 0);
        lv_obj_set_style_text_color(pomo_tag_label_, lv_color_hex(kAccentWarm), 0);
        lv_label_set_text(pomo_tag_label_, "番茄专注 · 25分钟");

        pomo_hint_label_ = lv_label_create(pomo_card_);
        lv_obj_set_pos(pomo_hint_label_, 18, 52);
        lv_obj_set_width(pomo_hint_label_, 170);
        lv_obj_set_style_text_font(pomo_hint_label_, font, 0);
        lv_obj_set_style_text_color(pomo_hint_label_, lv_color_hex(kInkMuted), 0);
        lv_label_set_text(pomo_hint_label_, "点击卡片开始专注");

        pomo_time_label_ = lv_label_create(pomo_card_);
        lv_obj_set_pos(pomo_time_label_, 208, 30);
        lv_obj_set_width(pomo_time_label_, 120);
        lv_obj_set_style_text_align(pomo_time_label_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(pomo_time_label_, &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_color(pomo_time_label_, lv_color_hex(kInkDark), 0);
        lv_label_set_text(pomo_time_label_, "25:00");

        pomo_reset_btn_ = lv_obj_create(pomo_card_);
        lv_obj_set_pos(pomo_reset_btn_, 344, 29);
        lv_obj_set_size(pomo_reset_btn_, 78, 44);
        lv_obj_set_style_radius(pomo_reset_btn_, 10, 0);
        lv_obj_set_style_bg_color(pomo_reset_btn_, lv_color_hex(kPaperBg), 0);
        lv_obj_set_style_bg_opa(pomo_reset_btn_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(pomo_reset_btn_, 1, 0);
        lv_obj_set_style_border_color(pomo_reset_btn_, lv_color_hex(kInkMuted), 0);
        lv_obj_set_style_pad_all(pomo_reset_btn_, 0, 0);
        lv_obj_remove_flag(pomo_reset_btn_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(pomo_reset_btn_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(pomo_reset_btn_, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(pomo_reset_btn_, PomoResetCb, LV_EVENT_CLICKED, this);

        pomo_reset_label_ = lv_label_create(pomo_reset_btn_);
        lv_obj_set_style_text_font(pomo_reset_label_, font, 0);
        lv_obj_set_style_text_color(pomo_reset_label_, lv_color_hex(kInkDark), 0);
        lv_label_set_text(pomo_reset_label_, "复位");
        lv_obj_center(pomo_reset_label_);

        // Lightweight bottom voice subtitle strip
        sub_strip_ = lv_obj_create(sheet_);
        lv_obj_set_pos(sub_strip_, 20, 246);
        lv_obj_set_size(sub_strip_, 440, 42);
        lv_obj_set_style_radius(sub_strip_, 10, 0);
        lv_obj_set_style_bg_color(sub_strip_, lv_color_hex(kPaperCard), 0);
        lv_obj_set_style_bg_opa(sub_strip_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(sub_strip_, 1, 0);
        lv_obj_set_style_border_color(sub_strip_, lv_color_hex(kRuleLine), 0);
        lv_obj_set_style_pad_hor(sub_strip_, 12, 0);
        lv_obj_set_style_pad_ver(sub_strip_, 8, 0);
        lv_obj_remove_flag(sub_strip_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(sub_strip_, LV_OBJ_FLAG_CLICKABLE);

        sub_label_ = lv_label_create(sub_strip_);
        lv_obj_set_width(sub_label_, 416);
        lv_label_set_long_mode(sub_label_, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(sub_label_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(sub_label_, font, 0);
        lv_obj_set_style_text_color(sub_label_, lv_color_hex(kInkDark), 0);
        lv_label_set_text(sub_label_, "轻声呼唤小瑞即可对话");

        UpdateClockAndStatusLocked(snap);
        UpdatePomodoroLocked();
        UpdateSubtitleLocked(snap);
    }

    void OnHide() override {
        mic_icon_.Unload(true);
        wx_icon_.Unload(true);
        root_ = nullptr;
        sheet_ = nullptr;
        date_label_ = nullptr;
        wx_row_ = nullptr;
        wx_icon_img_ = nullptr;
        wx_temp_label_ = nullptr;
        mute_btn_ = nullptr;
        mute_icon_img_ = nullptr;
        mute_label_ = nullptr;
        status_right_label_ = nullptr;
        top_rule_ = nullptr;
        clock_row_ = nullptr;
        clock_hm_label_ = nullptr;
        clock_sec_label_ = nullptr;
        pomo_card_ = nullptr;
        pomo_tag_label_ = nullptr;
        pomo_hint_label_ = nullptr;
        pomo_time_label_ = nullptr;
        pomo_reset_btn_ = nullptr;
        pomo_reset_label_ = nullptr;
        sub_strip_ = nullptr;
        sub_label_ = nullptr;
    }

    void OnFastTick(const PhaseBStateSnapshot& snap) override {
        UpdatePomodoroLocked();
        UpdateSubtitleLocked(snap);
    }

    void OnSlowTick(const PhaseBStateSnapshot& snap) override {
        UpdateClockAndStatusLocked(snap);
    }

    void OnStateChanged(const PhaseBStateSnapshot& snap) override {
        UpdateClockAndStatusLocked(snap);
        UpdateSubtitleLocked(snap);
    }

    void OnFontChanged(const lv_font_t* font) override {
        if (date_label_) lv_obj_set_style_text_font(date_label_, font, 0);
        if (mute_label_) lv_obj_set_style_text_font(mute_label_, font, 0);
        if (pomo_tag_label_) lv_obj_set_style_text_font(pomo_tag_label_, font, 0);
        if (pomo_hint_label_) lv_obj_set_style_text_font(pomo_hint_label_, font, 0);
        if (pomo_reset_label_) lv_obj_set_style_text_font(pomo_reset_label_, font, 0);
        if (sub_label_) lv_obj_set_style_text_font(sub_label_, font, 0);
    }

private:
    void UpdateClockAndStatusLocked(const PhaseBStateSnapshot& snap) {
        if (clock_hm_label_ == nullptr || clock_sec_label_ == nullptr) return;
        const time_t now = std::time(nullptr);
        struct tm tm_buf = {};
        localtime_r(&now, &tm_buf);
        if (tm_buf.tm_year + 1900 >= 2024) {
            char hm[8], sec[8], dbuf[48];
            std::strftime(hm, sizeof(hm), "%H:%M", &tm_buf);
            std::strftime(sec, sizeof(sec), ":%S", &tm_buf);
            std::snprintf(dbuf, sizeof(dbuf), "%04d-%02d-%02d %s · %s",
                          tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday,
                          WeekdayZh(tm_buf.tm_wday), ServerLinkText(snap.link_visual));
            lv_label_set_text(clock_hm_label_, hm);
            lv_label_set_text(clock_sec_label_, sec);
            lv_label_set_text(date_label_, dbuf);
        } else {
            lv_label_set_text(clock_hm_label_, "--:--");
            lv_label_set_text(clock_sec_label_, ":--");
            char dbuf[32];
            std::snprintf(dbuf, sizeof(dbuf), "纸墨桌钟 · %s", ServerLinkText(snap.link_visual));
            lv_label_set_text(date_label_, dbuf);
        }

        if (wx_row_ != nullptr && wx_icon_img_ != nullptr && wx_temp_label_ != nullptr && host_ != nullptr) {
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

        if (mute_btn_ != nullptr && mute_icon_img_ != nullptr && mute_label_ != nullptr && host_ != nullptr) {
            mic_icon_.LoadPng(host_, snap.muted ? "ic_mic_off.png" : "ic_mic_on_ink.png",
                              mute_icon_img_);
            lv_label_set_text(mute_label_, snap.muted ? "已静音" : "开麦");
            lv_obj_set_style_border_color(mute_btn_,
                                          lv_color_hex(snap.muted ? 0xFB7185 : kRuleLine), 0);
            lv_obj_set_style_text_color(mute_label_,
                                        lv_color_hex(snap.muted ? 0xB91C1C : kInkDark), 0);
        }

        if (snap.telemetry.has_battery) {
            char rbuf[24];
            std::snprintf(rbuf, sizeof(rbuf), "%u%%%s",
                          static_cast<unsigned>(snap.telemetry.battery_pct),
                          snap.telemetry.charging ? "+" : "");
            lv_label_set_text(status_right_label_, rbuf);
        } else {
            lv_label_set_text(status_right_label_, "");
        }
    }

    void UpdatePomodoroLocked() {
        if (host_ == nullptr || pomo_time_label_ == nullptr || pomo_hint_label_ == nullptr) return;
        const auto& pomo = host_->Pomodoro();
        char tb[16];
        std::snprintf(tb, sizeof(tb), "%02u:%02u",
                      static_cast<unsigned>(pomo.minutes()),
                      static_cast<unsigned>(pomo.seconds()));
        lv_label_set_text(pomo_time_label_, tb);

        const char* hint = "点击卡片开始专注";
        uint32_t border_col = kRuleLine;
        uint32_t tag_col = kAccentWarm;
        switch (pomo.state()) {
            case PomodoroState::kRunning:
                hint = "专注中 · 点击暂停";
                border_col = kAccentRun;
                tag_col = kAccentRun;
                break;
            case PomodoroState::kPaused:
                hint = "已暂停 · 点击继续";
                border_col = kAccentWarm;
                tag_col = kAccentWarm;
                break;
            case PomodoroState::kCompleted:
                hint = "专注完成！点击再来一轮";
                border_col = kAccentRun;
                tag_col = kAccentRun;
                break;
            case PomodoroState::kIdle:
            default:
                break;
        }
        lv_label_set_text(pomo_hint_label_, hint);
        lv_obj_set_style_border_color(pomo_card_, lv_color_hex(border_col), 0);
        lv_obj_set_style_text_color(pomo_tag_label_, lv_color_hex(tag_col), 0);
    }

    void UpdateSubtitleLocked(const PhaseBStateSnapshot& snap) {
        if (sub_label_ == nullptr) return;
        if (snap.subtitle_active && !snap.subtitle_visible.empty()) {
            lv_label_set_text(sub_label_, snap.subtitle_visible.c_str());
        } else if (snap.muted) {
            lv_label_set_text(sub_label_, "麦克风已静音 · 专注勿扰");
        } else {
            lv_label_set_text(sub_label_, "轻声呼唤小瑞即可对话");
        }
    }

    static void MuteClickCb(lv_event_t* e) {
        auto* self = static_cast<PaperClockView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->RequestMuteToggle();
    }

    static void PomoToggleCb(lv_event_t* e) {
        auto* self = static_cast<PaperClockView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        if (lv_event_get_target(e) == self->pomo_reset_btn_) return;
        self->host_->NotifyTouchActivity();
        self->host_->Pomodoro().Toggle(self->host_->CurrentNowMs());
        self->UpdatePomodoroLocked();
    }

    static void PomoResetCb(lv_event_t* e) {
        auto* self = static_cast<PaperClockView*>(lv_event_get_user_data(e));
        if (self == nullptr || self->host_ == nullptr) return;
        if (self->host_->WasSwipe() || self->host_->IsInTouchBootGuard()) return;
        self->host_->NotifyTouchActivity();
        self->host_->Pomodoro().Reset();
        self->UpdatePomodoroLocked();
    }

    PhaseBViewHost* host_ = nullptr;
    lv_obj_t* root_ = nullptr;
    lv_obj_t* sheet_ = nullptr;
    lv_obj_t* date_label_ = nullptr;
    lv_obj_t* wx_row_ = nullptr;
    lv_obj_t* wx_icon_img_ = nullptr;
    lv_obj_t* wx_temp_label_ = nullptr;
    lv_obj_t* mute_btn_ = nullptr;
    lv_obj_t* mute_icon_img_ = nullptr;
    lv_obj_t* mute_label_ = nullptr;
    lv_obj_t* status_right_label_ = nullptr;
    lv_obj_t* top_rule_ = nullptr;
    lv_obj_t* clock_row_ = nullptr;
    lv_obj_t* clock_hm_label_ = nullptr;
    lv_obj_t* clock_sec_label_ = nullptr;
    lv_obj_t* pomo_card_ = nullptr;
    lv_obj_t* pomo_tag_label_ = nullptr;
    lv_obj_t* pomo_hint_label_ = nullptr;
    lv_obj_t* pomo_time_label_ = nullptr;
    lv_obj_t* pomo_reset_btn_ = nullptr;
    lv_obj_t* pomo_reset_label_ = nullptr;
    lv_obj_t* sub_strip_ = nullptr;
    lv_obj_t* sub_label_ = nullptr;
    ManagedRgb565A8Sprite mic_icon_;
    ManagedRgb565A8Sprite wx_icon_;
};

}  // namespace

std::unique_ptr<PhaseBView> CreatePaperClockView() {
    return std::make_unique<PaperClockView>();
}

}  // namespace hm
