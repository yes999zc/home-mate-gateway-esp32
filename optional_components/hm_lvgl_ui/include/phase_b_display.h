// SPDX-License-Identifier: AGPL-3.0-only
// Tier 1 (CONFIG_HM_UI_LANDSCAPE_35): 480x320 Five-Screen XiaoRui-chan Phase B UI Shell.
// Enforces: zero lv_refr_now in callbacks, zero DisplayLockGuard in esp_timer or audio tasks,
// strict PSRAM single-active-screen/single-pose eviction, and cross-screen media/shutter overlay.

#ifndef HM_LVGL_UI_PHASE_B_DISPLAY_H_
#define HM_LVGL_UI_PHASE_B_DISPLAY_H_

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <lvgl.h>
#include <memory>
#include <string>

#include "audio_levels_atomic.h"
#include "phase_b_view.h"
#include "spi_lcd_panel.h"
#include "ui/display_interface.h"
#include "ui/five_screen_state.h"

namespace hm {

class PhaseBDisplay : public DisplayInterface, private PhaseBViewHost {
public:
    explicit PhaseBDisplay(SpiLcdPanel* panel);
    ~PhaseBDisplay() override;

    bool Init();

    // DisplayInterface overrides
    void SetAssistantState(const std::string& state) override;
    void SetSubtitle(const std::string& text) override;
    void ClearSubtitle() override;
    void SetLinkVisual(ServerLinkVisual visual) override;
    void SetMuteState(bool muted, bool synced) override;
    void SetTimeMs(uint64_t ts_ms) override;
    void SetWeather(const WeatherData& weather) override;
    void SetTelemetry(const DisplayTelemetry& telemetry) override;
    void ShowNotification(const std::string& text) override;

    bool ShowDisplayImage(const uint8_t* data, size_t len, uint32_t duration_ms) override;
    void DismissDisplayImage() override;
    bool SupportsDisplayImage() const override { return true; }

    void InstallCbinFont(const void* cbin_data) override;
    void SetAssetResolver(AssetResolverCb resolver) override;
    bool SetRotated180(bool rotated) override;
    void StartRotationTimer(uint32_t period_ms, std::function<void()> cb) override;

    void SetOnMuteToggle(std::function<void()> cb) override { on_mute_toggle_ = std::move(cb); }
    void SetOnActionTap(std::function<void()> cb) override { on_action_tap_ = std::move(cb); }
    void SetOnTouchActivity(std::function<void()> cb) override {
        on_touch_activity_ = std::move(cb);
    }
    void SetOnPageChanged(std::function<void(uint8_t)> cb) override {
        on_page_changed_ = std::move(cb);
    }
    void SetOnCameraCapturePressed(std::function<void()> cb) override {
        on_camera_capture_pressed_ = std::move(cb);
    }
    void SetOnBrightnessCycle(std::function<void()> cb) override {
        on_brightness_cycle_ = std::move(cb);
    }
    void SetOnVolumeStep(std::function<void(int)> cb) override {
        on_volume_step_ = std::move(cb);
    }
    void SetOnCameraFlipToggled(std::function<void(bool)> cb) override {
        on_camera_flip_toggled_ = std::move(cb);
    }
    void SetOnShakeDetected(std::function<void()> cb) override {
        on_shake_detected_ = std::move(cb);
    }

    // Lock-free 8-band audio spectrum push (MUST NOT acquire DisplayLockGuard)
    void SetAudioLevels(const std::array<uint8_t, 8>& bands,
                        uint8_t overall_energy,
                        bool from_playback) override;

    // Camera shutter & state sync hooks
    void ShowShutterPreviewNotice(const std::string& text, uint32_t duration_ms = 1500) override;
    void ShowShutterPreview(const uint8_t* jpeg_data,
                            size_t jpeg_len,
                            uint32_t duration_ms = 1500) override;
    void SetCameraState(bool ready, bool flipped, const std::string& sensor_name = "") override;
    void SetBacklightState(uint8_t brightness_pct, bool dimmed) override;
    void SetActivePage(uint8_t page_index) override;
    void SetVolumePct(int volume_pct) override;

    // IMU sample & adaptive polling hooks
    void OnImuAccelSample(int16_t ax_mg,
                          int16_t ay_mg,
                          int16_t az_mg,
                          bool rotated_180,
                          uint64_t now_ms) override;
    bool ShouldLockAutoRotation() const override {
        return lock_auto_rotation_.load(std::memory_order_acquire);
    }
    bool WantsFastImuPolling() const override {
        return want_fast_imu_.load(std::memory_order_acquire);
    }
    void SetRotationTimerPeriodMs(uint32_t period_ms) override;

private:
    // PhaseBViewHost implementation
    const lv_font_t* ActiveFont() const override;
    bool ResolveAsset(const char* filename, const void** out_ptr, size_t* out_size) const override;
    uint64_t CurrentNowMs() const override { return NowMs(); }
    XiaoRuiPersonaController& Persona() override { return persona_; }
    PomodoroController& Pomodoro() override { return pomodoro_; }
    FlappyXiaoRuiGame& FlappyGame() override { return flappy_; }
    TiltStarGame& TiltGame() override { return tilt_star_; }
    bool WasSwipe() const override { return was_swipe_; }
    bool IsInTouchBootGuard() const override;
    void NotifyTouchActivity() override;
    void RequestMuteToggle() override;
    void RequestCameraCapture() override;
    void RequestBrightnessCycle() override;
    void RequestVolumeStep(int delta) override;
    void RequestCameraFlipToggle(bool flipped) override;
    void RequestActionTap() override;
    void SetGameImuFlags(bool fast_imu, bool lock_rot) override;

    static uint64_t NowMs();
    void BuildUiLocked();
    void EnsureIndevHookLocked();
    void SwitchToPageLocked(FiveScreenPage target, bool notify_callback);
    void UpdateDotsLocked();
    void ApplyFontsLocked();
    PhaseBStateSnapshot BuildSnapshotLocked();
    bool ShowMediaBufferLocked(uint8_t* buf,
                               uint32_t w,
                               uint32_t h,
                               uint32_t byte_size,
                               uint32_t duration_ms,
                               const char* caption);
    void DismissMediaLocked();
    void HideShutterNoticeLocked();
    void HideToastLocked();

    static void IndevEventCb(lv_event_t* e);
    static void DotsBarClickCb(lv_event_t* e);
    static void MediaTapCb(lv_event_t* e);
    static void MediaTimerCb(lv_timer_t* timer);
    static void ShutterTimerCb(lv_timer_t* timer);
    static void ToastTimerCb(lv_timer_t* timer);
    static void UiTickCb(lv_timer_t* timer);
    static void SlowTickCb(lv_timer_t* timer);
    static void RotationTimerCb(lv_timer_t* timer);

    SpiLcdPanel* panel_ = nullptr;
    lv_font_t* cbin_font_ = nullptr;
    AssetResolverCb asset_resolver_;

    FiveScreenNav nav_;
    XiaoRuiPersonaController persona_;
    PomodoroController pomodoro_;
    FlappyXiaoRuiGame flappy_;
    TiltStarGame tilt_star_;
    std::unique_ptr<PhaseBView> active_view_;
    FiveScreenPage rendered_page_ = FiveScreenPage::kAnimeTheater;
    bool initial_view_built_ = false;
    uint64_t init_ms_ = 0;

    std::string assistant_state_ = "idle";
    ServerLinkVisual link_visual_ = ServerLinkVisual::kOffline;
    bool muted_ = false;
    bool mute_synced_ = false;
    DisplayTelemetry telemetry_;
    bool camera_ready_ = false;
    bool camera_flipped_ = false;
    std::string camera_sensor_name_;
    uint8_t brightness_pct_ = 60;
    bool backlight_dimmed_ = false;
    int volume_pct_ = 65;
    bool rotated_180_ = false;
    WeatherData weather_;

    AudioLevelsAtomic audio_atomics_;
    AudioLevelsSnapshot audio_snap_;
    std::atomic<bool> want_fast_imu_{false};
    std::atomic<bool> lock_auto_rotation_{false};

    // Subtitle typewriter state
    std::string subtitle_full_;
    std::string subtitle_visible_;
    size_t subtitle_pos_ = 0;
    int subtitle_hold_ticks_ = 0;
    uint8_t type_div_ = 0;

    // Swipe / touch state
    lv_indev_t* touch_indev_ = nullptr;
    bool swipe_tracking_ = false;
    lv_point_t swipe_start_{0, 0};
    bool was_swipe_ = false;

    // Media / shutter overlay state (PSRAM buffer freed immediately on dismiss)
    bool media_active_ = false;
    uint8_t* media_buf_ = nullptr;
    lv_image_dsc_t media_dsc_ = {};
    lv_obj_t* view_host_ = nullptr;
    lv_obj_t* dots_bar_ = nullptr;
    lv_obj_t* dots_[kFiveScreenCount] = {};
    lv_obj_t* preview_overlay_ = nullptr;
    lv_obj_t* preview_img_ = nullptr;
    lv_obj_t* preview_caption_ = nullptr;
    lv_obj_t* shutter_pill_ = nullptr;
    lv_obj_t* shutter_label_ = nullptr;
    lv_obj_t* toast_pill_ = nullptr;
    lv_obj_t* toast_label_ = nullptr;

    lv_timer_t* media_timer_ = nullptr;
    lv_timer_t* shutter_timer_ = nullptr;
    lv_timer_t* toast_timer_ = nullptr;
    lv_timer_t* ui_tick_timer_ = nullptr;
    lv_timer_t* slow_tick_timer_ = nullptr;
    lv_timer_t* rotation_timer_ = nullptr;

    std::function<void()> rotation_cb_;
    std::function<void()> on_mute_toggle_;
    std::function<void()> on_action_tap_;
    std::function<void()> on_touch_activity_;
    std::function<void(uint8_t)> on_page_changed_;
    std::function<void()> on_camera_capture_pressed_;
    std::function<void()> on_brightness_cycle_;
    std::function<void(int)> on_volume_step_;
    std::function<void(bool)> on_camera_flip_toggled_;
    std::function<void()> on_shake_detected_;
};

}  // namespace hm

#endif  // HM_LVGL_UI_PHASE_B_DISPLAY_H_
