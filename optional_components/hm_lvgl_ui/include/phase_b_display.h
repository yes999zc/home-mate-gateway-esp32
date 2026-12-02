// SPDX-License-Identifier: AGPL-3.0-only
// Tier 1 (CONFIG_HM_UI_LANDSCAPE_35): 480x320 Paper-and-Ink Persona Phase B UI.
// Views A/B/C/D + Chrome Dino + Typewriter Subtitle + 3-State Link Bar + DisplayImage.

#ifndef HM_LVGL_UI_PHASE_B_DISPLAY_H_
#define HM_LVGL_UI_PHASE_B_DISPLAY_H_

#include <cstdint>
#include <functional>
#include <lvgl.h>
#include <string>

#include "spi_lcd_panel.h"
#include "ui/display_interface.h"
#include "ui/ui_log.h"

namespace hm {

class PhaseBDisplay : public DisplayInterface {
public:
    explicit PhaseBDisplay(SpiLcdPanel* panel);
    ~PhaseBDisplay() override;

    bool Init();

    void SetAssistantState(const std::string& state) override;
    void SetSubtitle(const std::string& text) override;
    void ClearSubtitle() override;
    void SetLinkVisual(ServerLinkVisual visual) override;
    void SetMuteState(bool muted, bool synced) override;
    void SetTimeMs(uint64_t ts_ms) override;
    void SetTelemetry(const DisplayTelemetry& telemetry) override;

    bool ShowDisplayImage(const uint8_t* data, size_t len, uint32_t duration_ms) override;
    void DismissDisplayImage() override;
    bool SupportsDisplayImage() const override { return true; }

    void InstallCbinFont(const void* cbin_data) override;
    bool SetRotated180(bool rotated) override;
    void StartRotationTimer(uint32_t period_ms, std::function<void()> cb) override;

    void SetOnMuteToggle(std::function<void()> cb) override { on_mute_toggle_ = std::move(cb); }
    void SetOnActionTap(std::function<void()> cb) override { on_action_tap_ = std::move(cb); }

private:
    enum class View : uint8_t { kA = 0, kB = 1, kC = 2, kD = 3 };

    const lv_font_t* ActiveFont() const;
    const char* StateLabelZh() const;
    const char* MuteLabelZh() const;

    void BuildUiLocked();
    void ApplyViewLayoutLocked();
    void ApplyFontsLocked();
    void UpdateLinkVisualLocked(bool force);
    void UpdateTelemetryLocked();
    void UpdateLogsLocked();
    void StartDotBreathingLocked();
    void StopDotBreathingLocked();
    void DismissMediaLocked();
    void SetPhaseBVisibleLocked(bool visible);

    static void BrandClickCb(lv_event_t* e);
    static void MuteClickCb(lv_event_t* e);
    static void ScreenClickCb(lv_event_t* e);
    static void GameTapCb(lv_event_t* e);
    static void MediaTapCb(lv_event_t* e);
    static void MediaTimerCb(lv_timer_t* timer);
    static void PhaseBTickCb(lv_timer_t* timer);
    static void ADinoTickCb(lv_timer_t* timer);
    static void GameTickCb(lv_timer_t* timer);
    static void TypewriterTickCb(lv_timer_t* timer);
    static void RotationTimerCb(lv_timer_t* timer);

    SpiLcdPanel* panel_ = nullptr;
    lv_font_t* cbin_font_ = nullptr;

    View view_ = View::kA;
    std::string assistant_state_ = "idle";
    ServerLinkVisual link_visual_ = ServerLinkVisual::kOffline;
    bool link_initialized_ = false;
    bool muted_ = false;
    bool mute_synced_ = false;
    bool dot_breathing_ = false;
    DisplayTelemetry telemetry_;

    // Subtitle typewriter state
    std::string subtitle_full_;
    size_t subtitle_pos_ = 0;
    int subtitle_hold_ticks_ = 0;

    // Media preview overlay state (PSRAM buffer freed immediately on dismiss)
    bool media_active_ = false;
    uint8_t* media_buf_ = nullptr;
    lv_image_dsc_t media_dsc_ = {};
    lv_obj_t* preview_overlay_ = nullptr;
    lv_obj_t* preview_img_ = nullptr;
    lv_timer_t* media_timer_ = nullptr;

    // Phase B widgets
    lv_obj_t* bg_ = nullptr;
    lv_obj_t* top_bar_ = nullptr;
    lv_obj_t* link_dot_ = nullptr;
    lv_obj_t* brand_label_ = nullptr;
    lv_obj_t* link_state_ = nullptr;
    lv_obj_t* mute_label_ = nullptr;
    lv_obj_t* time_label_ = nullptr;
    lv_obj_t* log_labels_[8] = {};
    lv_obj_t* a_sep_ = nullptr;
    lv_obj_t* a_hlines_[3] = {};
    lv_obj_t* a_metric_titles_[3] = {};
    lv_obj_t* a_metric_values_[3] = {};
    lv_obj_t* baseline_ = nullptr;
    lv_obj_t* cards_[6] = {};
    lv_obj_t* card_values_[6] = {};
    lv_obj_t* debug_line_ = nullptr;
    lv_obj_t* avatar_ = nullptr;
    lv_obj_t* subtitle_bar_ = nullptr;
    lv_obj_t* subtitle_label_ = nullptr;

    // View A dino strip
    lv_obj_t* dino_root_ = nullptr;
    lv_obj_t* dino_sprite_ = nullptr;
    lv_obj_t* dino_cactus_ = nullptr;
    int dino_cactus_x_ = 480;
    bool dino_legs_ = false;

    // View D dino game
    lv_obj_t* game_view_ = nullptr;
    lv_obj_t* game_ground_a_ = nullptr;
    lv_obj_t* game_dino_ = nullptr;
    lv_obj_t* game_cactus_ = nullptr;
    lv_obj_t* game_ptero_ = nullptr;
    lv_obj_t* game_score_ = nullptr;
    uint32_t game_score_val_ = 0;
    int game_cactus_x_ = 480;
    int game_ptero_x_ = 480;
    int game_ptero_y_ = 75;
    int game_cooldown_ = 280;
    int game_invincible_ = 0;
    int game_dino_y_ = 80;
    int game_vy_ = 0;
    bool game_jumping_ = false;
    bool game_large_cactus_ = false;
    bool game_ptero_active_ = false;
    uint8_t game_frame_ = 0;

    lv_timer_t* phase_b_timer_ = nullptr;
    lv_timer_t* a_dino_timer_ = nullptr;
    lv_timer_t* game_timer_ = nullptr;
    lv_timer_t* type_timer_ = nullptr;
    lv_timer_t* rotation_timer_ = nullptr;

    UiLogLine log_snap_[10];
    std::function<void()> rotation_cb_;
    std::function<void()> on_mute_toggle_;
    std::function<void()> on_action_tap_;
};

}  // namespace hm

#endif  // HM_LVGL_UI_PHASE_B_DISPLAY_H_
