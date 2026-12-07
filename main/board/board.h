// SPDX-License-Identifier: AGPL-3.0-only
// Hardware Board abstraction for multi-board Home Mate ESP32 Gateway.

#ifndef HM_BOARD_BOARD_H_
#define HM_BOARD_BOARD_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "board/audio_codec.h"
#include "ui/display_interface.h"

namespace hm {

struct BoardCallbacks {
    std::function<void()> on_action_press;         // BOOT short press / screen tap
    std::function<void()> on_mute_toggle;          // Touch mute / VOL- long press
    std::function<void(int)> on_volume_step;       // CubeBox VOL+/VOL- short press (+10 / -10)
    std::function<void()> on_brightness_cycle;     // CubeBox VOL+ 1.5 s long press / Screen 4 tile
    std::function<void()> on_factory_reset;        // BOOT 3 s long press
    std::function<void(bool)> on_rotation_persist; // Defer NVS rotation write off LVGL timer
    std::function<void()> on_camera_capture_press; // BOOT double-click / Screen 4 snap tile
    std::function<void()> on_touch_activity;       // Touch / shake wakes dimmed backlight
    std::function<void(uint8_t)> on_page_persist;  // Defer NVS ui_page write
    std::function<void(uint8_t)> on_brightness_persist;  // Defer NVS bl_pct write
    std::function<void(bool)> on_camera_flip_persist;    // Defer NVS cam_flip write
};

class Board {
public:
    virtual ~Board() = default;

    virtual bool Init(BoardCallbacks callbacks) = 0;

    virtual const char* ModelName() const = 0;
    virtual const char* AudioProfile() const = 0;
    virtual bool SupportsFullDuplex() const = 0;
    virtual std::vector<std::string> Capabilities() const = 0;

    virtual AudioCodec* GetAudioCodec() = 0;
    virtual DisplayInterface* GetDisplay() = 0;

    // Optional board-level brightness cycling (invoked safely on app main task).
    virtual void CycleBrightness() {}

    // Persist IMU screen rotation to NVS (invoked safely on app main task).
    virtual void PersistRotation(bool rotated) { (void)rotated; }

    // Optional battery/charging telemetry (returns false when board has no battery sensor).
    virtual bool HasBattery() const { return false; }
    virtual uint8_t GetBatteryLevel() const { return 0; }
    virtual bool IsCharging() const { return false; }

    // Optional DVP camera capability & capture (safe defaults for CubeBox/Headless).
    virtual bool HasCamera() const { return false; }
    virtual bool CaptureCameraJpeg(uint32_t max_width,
                                   uint8_t quality,
                                   std::vector<uint8_t>* out_jpeg,
                                   uint16_t* out_w,
                                   uint16_t* out_h,
                                   std::string* out_err = nullptr) {
        (void)max_width;
        (void)quality;
        if (out_jpeg != nullptr) out_jpeg->clear();
        if (out_w != nullptr) *out_w = 0;
        if (out_h != nullptr) *out_h = 0;
        if (out_err != nullptr) *out_err = "camera_not_available";
        return false;
    }
    virtual bool IsCameraFlipped() const { return false; }
    virtual bool SetCameraFlipped(bool flipped) {
        (void)flipped;
        return false;
    }
    virtual std::string CameraSensorName() const { return ""; }

    // Optional PWM backlight & battery auto-dim power policy hooks (invoked on app_main).
    virtual void SetBrightness(int percent) { (void)percent; }
    virtual int GetBrightness() const { return 85; }
    virtual void NotifyUserActivity() {}
    virtual void TickPowerPolicy() {}

    // Deferred NVS persistence helpers (invoked safely on app_main).
    virtual uint8_t LoadSavedPage() const { return 0; }
    virtual void PersistPage(uint8_t page) { (void)page; }
    virtual void PersistBrightness(uint8_t pct) { (void)pct; }
    virtual void PersistCameraFlip(bool flipped) { (void)flipped; }
};

// Factory instantiating the board selected via Kconfig (boards/*.defaults).
std::unique_ptr<Board> CreateSelectedBoard();

// Shared inline factory reset helper (erases NVS + otadata and reboots; never uses SystemReset).
void PerformFactoryResetAndReboot();

}  // namespace hm

#endif  // HM_BOARD_BOARD_H_
