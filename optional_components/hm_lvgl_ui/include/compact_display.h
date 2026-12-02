// SPDX-License-Identifier: AGPL-3.0-only
// Tier 2 (CONFIG_HM_UI_COMPACT): Single companion screen adaptive to 240x240
// (Xingzhi Cube 1.54" / Desk Mate Cube) and small TFT panels (160x128..320x240).

#ifndef HM_LVGL_UI_COMPACT_DISPLAY_H_
#define HM_LVGL_UI_COMPACT_DISPLAY_H_

#include <cstdint>
#include <lvgl.h>
#include <string>

#include "spi_lcd_panel.h"
#include "ui/display_interface.h"

namespace hm {

class CompactDisplay : public DisplayInterface {
public:
    explicit CompactDisplay(SpiLcdPanel* panel);
    ~CompactDisplay() override;

    bool Init();

    void SetAssistantState(const std::string& state) override;
    void SetSubtitle(const std::string& text) override;
    void ClearSubtitle() override;
    void SetLinkVisual(ServerLinkVisual visual) override;
    void SetMuteState(bool muted, bool synced) override;
    void SetTelemetry(const DisplayTelemetry& telemetry) override;
    void ShowNotification(const std::string& text) override;

    bool ShowDisplayImage(const uint8_t* data, size_t len, uint32_t duration_ms) override;
    void DismissDisplayImage() override;
    bool SupportsDisplayImage() const override { return true; }

    void InstallCbinFont(const void* cbin_data) override;

private:
    const lv_font_t* ActiveFont() const;
    void BuildUiLocked();
    void ApplyFontsLocked();
    void UpdateTopStatusLocked();
    void DismissMediaLocked();

    static void MediaTimerCb(lv_timer_t* timer);
    static void ToastTimerCb(lv_timer_t* timer);

    SpiLcdPanel* panel_ = nullptr;
    lv_font_t* cbin_font_ = nullptr;
    ServerLinkVisual link_visual_ = ServerLinkVisual::kOffline;
    DisplayTelemetry telemetry_;

    lv_obj_t* top_status_ = nullptr;
    lv_obj_t* brand_ = nullptr;
    lv_obj_t* face_ = nullptr;
    lv_obj_t* left_eye_ = nullptr;
    lv_obj_t* right_eye_ = nullptr;
    lv_obj_t* mouth_ = nullptr;
    lv_obj_t* mute_label_ = nullptr;
    lv_obj_t* subtitle_card_ = nullptr;
    lv_obj_t* subtitle_label_ = nullptr;
    lv_obj_t* toast_label_ = nullptr;

    lv_obj_t* preview_overlay_ = nullptr;
    lv_obj_t* preview_img_ = nullptr;
    uint8_t* media_buf_ = nullptr;
    lv_image_dsc_t media_dsc_ = {};
    lv_timer_t* media_timer_ = nullptr;
    lv_timer_t* toast_timer_ = nullptr;
};

}  // namespace hm

#endif  // HM_LVGL_UI_COMPACT_DISPLAY_H_
