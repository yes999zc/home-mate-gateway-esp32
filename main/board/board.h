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
    std::function<void()> on_brightness_cycle;     // CubeBox VOL+ 1.5 s long press
    std::function<void()> on_factory_reset;        // BOOT 3 s long press
    std::function<void(bool)> on_rotation_persist; // Defer NVS rotation write off LVGL timer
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
};

// Factory instantiating the board selected via Kconfig (boards/*.defaults).
std::unique_ptr<Board> CreateSelectedBoard();

// Shared inline factory reset helper (erases NVS + otadata and reboots; never uses SystemReset).
void PerformFactoryResetAndReboot();

}  // namespace hm

#endif  // HM_BOARD_BOARD_H_
