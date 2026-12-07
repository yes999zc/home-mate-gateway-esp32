// SPDX-License-Identifier: AGPL-3.0-only
// CHD-ESP32-S3-BOX DVP Camera driver (esp32-camera ~2.1.8 over shared I2C1 sccb-ng.c).
// Supports OV2640 / OV3660 / OV5640 (native JPEG) and GC2145 / GC0308 (RGB565 -> fmt2jpg).
// Hardware invariants:
//   - Reuses shared I2C1 bus (pin_sccb_sda = -1, pin_sccb_scl = -1, sccb_i2c_port = 1)
//   - Uses LEDC_TIMER_2 / LEDC_CHANNEL_1 for XCLK (GPIO39 @ 16 MHz)
//   - On-demand standby: after boot probe confirms sensor availability, stops XCLK/DVP DMA
//     and frees framebuffer PSRAM until a capture is requested (eliminating idle 16 MHz EMI
//     against the FT6336 capacitive touch panel and saving ~614 KB PSRAM).
//   - Never persists captured photos to Flash, NVS, or SPIFFS

#ifndef HM_BOARD_CHD_CAMERA_H_
#define HM_BOARD_CHD_CAMERA_H_

#include <sdkconfig.h>

#ifdef CONFIG_HM_BOARD_CHD_BOX_LCD35

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace hm {

class ChdCamera {
public:
    static constexpr size_t kMaxRawJpegBytes = 92 * 1024;  // <= 128 KiB Base64 ceiling

    ChdCamera() = default;
    ~ChdCamera();

    ChdCamera(const ChdCamera&) = delete;
    ChdCamera& operator=(const ChdCamera&) = delete;

    // Must be called strictly BEFORE Icm42607::Init(i2c_bus_) so transient probe
    // handles on I2C1 are cleaned up before IMU initialization.
    // Probes the sensor once, records capabilities, then enters idle standby.
    bool Init(bool initial_flip, bool screen_rotated_180);
    void Deinit();

    bool ready() const { return ready_.load(std::memory_order_acquire); }
    bool is_flipped() const { return cam_flip_.load(std::memory_order_relaxed); }
    std::string sensor_name() const;

    bool SetFlipped(bool flipped);
    void SetScreenRotated180(bool rotated_180);

    bool CaptureJpeg(uint32_t max_width,
                     uint8_t quality,
                     std::vector<uint8_t>* out_jpeg,
                     uint16_t* out_w,
                     uint16_t* out_h,
                     std::string* out_err = nullptr);

private:
    bool PowerUpLocked(bool allow_probe_fallback);
    void EnterStandbyLocked();
    void ApplyEffectiveFlipLocked();
    void AcquirePsramReserveLocked();
    void ReleasePsramReserveLocked();

    mutable std::mutex cam_mutex_;
    std::atomic<bool> ready_{false};
    std::atomic<bool> cam_flip_{false};
    bool active_ = false;
    bool screen_rotated_180_ = false;
    bool applied_effective_flip_ = false;
    bool has_applied_flip_ = false;
    bool is_rgb565_ = false;
    uint16_t sensor_pid_ = 0;
    std::string sensor_name_;
    // Boot-reserved contiguous PSRAM slab handed off to esp_camera_init() and
    // re-acquired on standby to prevent long-uptime PSRAM fragmentation OOM (P1-1).
    void* psram_reserve_ = nullptr;
    size_t psram_reserve_bytes_ = 0;
};

}  // namespace hm

#endif  // CONFIG_HM_BOARD_CHD_BOX_LCD35

#endif  // HM_BOARD_CHD_CAMERA_H_
