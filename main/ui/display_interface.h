// SPDX-License-Identifier: AGPL-3.0-only
// Unified Display / Presentation abstraction shared across all 3 UI tiers:
//   - Tier 1 (CONFIG_HM_UI_LANDSCAPE_35): 480x320 Paper-and-Ink Persona Phase B
//   - Tier 2 (CONFIG_HM_UI_COMPACT):      240x240 Compact Companion UI (CubeBox)
//   - Tier 3 (CONFIG_HM_UI_NONE):         Headless optional WS2812/GPIO LED

#ifndef HM_UI_DISPLAY_INTERFACE_H_
#define HM_UI_DISPLAY_INTERFACE_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "ui/server_link_ui.h"
#include "ui/weather_client.h"

namespace hm {

struct DisplayTelemetry {
    int wifi_rssi = 0;
    uint32_t free_sram_kb = 0;
    uint32_t free_psram_kb = 0;
    uint32_t uplink_chunks = 0;
    uint32_t playback_chunks = 0;
    int volume_pct = 65;
    bool full_duplex = false;
    bool has_battery = false;
    uint8_t battery_pct = 0;
    bool charging = false;
    bool camera_ready = false;
    bool camera_flipped = false;
    uint8_t brightness_pct = 60;
};

class DisplayInterface {
public:
    virtual ~DisplayInterface() = default;

    // Semantic state from CoreFrame::AssistantState
    // ("idle"|"listening"|"wake"|"thinking"|"speaking"|"music"|"muted"|"error")
    virtual void SetAssistantState(const std::string& state) = 0;

    // Subtitle text from CoreFrame::PlayBegin.text / Play.text
    virtual void SetSubtitle(const std::string& text) { (void)text; }
    virtual void ClearSubtitle() {}

    // Top-bar / LED connectivity state
    virtual void SetLinkVisual(ServerLinkVisual visual) { (void)visual; }

    // Confirmed mute state (bidirectional with Core MuteSet / MuteState)
    virtual void SetMuteState(bool muted, bool synced) {
        (void)muted;
        (void)synced;
    }

    // Clock projection from CoreFrame::TimeSet
    virtual void SetTimeMs(uint64_t ts_ms) { (void)ts_ms; }

    // Weather snapshot from CoreFrame::WeatherSet or standalone plain-HTTP Open-Meteo fallback
    virtual void SetWeather(const WeatherData& weather) { (void)weather; }

    // Periodic telemetry snapshot for Phase B cards / A-view metrics
    virtual void SetTelemetry(const DisplayTelemetry& telemetry) { (void)telemetry; }

    // Short transient notification (e.g., volume/brightness on CubeBox)
    virtual void ShowNotification(const std::string& text) { (void)text; }

    // Screen-cast preview (Phase 4: CoreFrame::DisplayImage / DismissImage).
    // Takes ownership or copies validated PNG / Baseline JPEG (SOF0) bytes.
    // Returns true if accepted & displayed.
    virtual bool ShowDisplayImage(const uint8_t* data, size_t len, uint32_t duration_ms) {
        (void)data;
        (void)len;
        (void)duration_ms;
        return false;
    }
    virtual void DismissDisplayImage() {}

    // Optional CJK font binary from `assets` partition (LVGL tiers only)
    virtual void InstallCbinFont(const void* cbin_data) { (void)cbin_data; }

    // Optional AssetsPartition resolver (`"ui/<filename>"` -> mmap'd bytes + size)
    using AssetResolverCb = std::function<bool(const std::string&, const void**, size_t*)>;
    virtual void SetAssetResolver(AssetResolverCb resolver) { (void)resolver; }

    // Hardware 0/180 rotation (CHD 3.5" tier)
    virtual bool SetRotated180(bool rotated) {
        (void)rotated;
        return false;
    }
    virtual void StartRotationTimer(uint32_t period_ms, std::function<void()> cb) {
        (void)period_ms;
        (void)cb;
    }

    // Touch / UI interaction callbacks back to Gateway orchestrator
    virtual void SetOnMuteToggle(std::function<void()> cb) { (void)cb; }
    virtual void SetOnActionTap(std::function<void()> cb) { (void)cb; }
    virtual void SetOnTouchActivity(std::function<void()> cb) { (void)cb; }
    virtual void SetOnPageChanged(std::function<void(uint8_t)> cb) { (void)cb; }
    virtual void SetOnCameraCapturePressed(std::function<void()> cb) { (void)cb; }
    virtual void SetOnBrightnessCycle(std::function<void()> cb) { (void)cb; }
    virtual void SetOnVolumeStep(std::function<void(int)> cb) { (void)cb; }
    virtual void SetOnCameraFlipToggled(std::function<void(bool)> cb) { (void)cb; }
    virtual void SetOnShakeDetected(std::function<void()> cb) { (void)cb; }

    // True when this display supports CoreFrame::DisplayImage
    virtual bool SupportsDisplayImage() const { return false; }

    // Non-blocking 8-band PCM audio spectrum & overall energy (0..100).
    // Implementations MUST NOT acquire DisplayLockGuard inside audio tasks.
    virtual void SetAudioLevels(const std::array<uint8_t, 8>& bands,
                                uint8_t overall_energy,
                                bool from_playback) {
        (void)bands;
        (void)overall_energy;
        (void)from_playback;
    }

    // Camera shutter notice / live preview & diagnostic state hooks
    virtual void ShowShutterPreviewNotice(const std::string& text,
                                          uint32_t duration_ms = 1500) {
        (void)duration_ms;
        ShowNotification(text);
    }
    virtual void ShowShutterPreview(const uint8_t* jpeg_data,
                                    size_t jpeg_len,
                                    uint32_t duration_ms = 1500) {
        (void)jpeg_data;
        (void)jpeg_len;
        (void)duration_ms;
    }
    virtual void SetCameraState(bool ready, bool flipped,
                                const std::string& sensor_name = "") {
        (void)ready;
        (void)flipped;
        (void)sensor_name;
    }

    // Five-screen state synchronization hooks
    virtual void SetBacklightState(uint8_t brightness_pct, bool dimmed) {
        (void)brightness_pct;
        (void)dimmed;
    }
    virtual void SetActivePage(uint8_t page_index) { (void)page_index; }
    virtual void SetVolumePct(int volume_pct) { (void)volume_pct; }

    // IMU acceleration sample feed (Screen 1 shake->dizzy & Screen 5 TiltStarGame)
    virtual void OnImuAccelSample(int16_t ax_mg,
                                  int16_t ay_mg,
                                  int16_t az_mg,
                                  bool rotated_180,
                                  uint64_t now_ms) {
        (void)ax_mg;
        (void)ay_mg;
        (void)az_mg;
        (void)rotated_180;
        (void)now_ms;
    }
    virtual bool ShouldLockAutoRotation() const { return false; }
    virtual bool WantsFastImuPolling() const { return false; }
    virtual void SetRotationTimerPeriodMs(uint32_t period_ms) { (void)period_ms; }
};

}  // namespace hm

#endif  // HM_UI_DISPLAY_INTERFACE_H_
