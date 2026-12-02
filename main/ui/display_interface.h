// SPDX-License-Identifier: AGPL-3.0-only
// Unified Display / Presentation abstraction shared across all 3 UI tiers:
//   - Tier 1 (CONFIG_HM_UI_LANDSCAPE_35): 480x320 Paper-and-Ink Persona Phase B
//   - Tier 2 (CONFIG_HM_UI_COMPACT):      240x240 Compact Companion UI (CubeBox)
//   - Tier 3 (CONFIG_HM_UI_NONE):         Headless optional WS2812/GPIO LED

#ifndef HM_UI_DISPLAY_INTERFACE_H_
#define HM_UI_DISPLAY_INTERFACE_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "ui/server_link_ui.h"

namespace hm {

struct DisplayTelemetry {
    int wifi_rssi = 0;
    uint32_t free_sram_kb = 0;
    uint32_t uplink_chunks = 0;
    uint32_t playback_chunks = 0;
    int volume_pct = 65;
    bool full_duplex = false;
    bool has_battery = false;
    uint8_t battery_pct = 0;
    bool charging = false;
};

class DisplayInterface {
public:
    virtual ~DisplayInterface() = default;

    // Semantic state from CoreFrame::AssistantState
    // ("idle"|"listening"|"wake"|"thinking"|"speaking"|"music"|"muted"|"error")
    virtual void SetAssistantState(const std::string& state) = 0;

    // Subtitle text from CoreFrame::PlayBegin.text / Play.text
    virtual void SetSubtitle(const std::string& text) {}
    virtual void ClearSubtitle() {}

    // Top-bar / LED connectivity state
    virtual void SetLinkVisual(ServerLinkVisual visual) {}

    // Confirmed mute state (bidirectional with Core MuteSet / MuteState)
    virtual void SetMuteState(bool muted, bool synced) {}

    // Clock projection from CoreFrame::TimeSet
    virtual void SetTimeMs(uint64_t ts_ms) {}

    // Periodic telemetry snapshot for Phase B cards / A-view metrics
    virtual void SetTelemetry(const DisplayTelemetry& telemetry) {}

    // Short transient notification (e.g., volume/brightness on CubeBox)
    virtual void ShowNotification(const std::string& text) {}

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

    // True when this display supports CoreFrame::DisplayImage
    virtual bool SupportsDisplayImage() const { return false; }
};

}  // namespace hm

#endif  // HM_UI_DISPLAY_INTERFACE_H_
