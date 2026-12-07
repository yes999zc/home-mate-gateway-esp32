// SPDX-License-Identifier: AGPL-3.0-only
// CHD-ESP32-S3-BOX DVP Camera driver implementation (with on-demand idle standby).

#include "board/chd_camera.h"

#ifdef CONFIG_HM_BOARD_CHD_BOX_LCD35

#include <algorithm>
#include <cstdlib>
#include <esp_camera.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "board/chd_box_config.h"
#include "protocol/northbound_frames.h"
#include "touch_ft6336.h"

namespace hm {

namespace {
constexpr const char* kTag = "HM_CAM";
// VGA RGB565 (640x480x2 = 614,400 B) + 64 KiB fragmentation slack; JPEG 2x96 KiB + 32 KiB slack.
constexpr size_t kRgb565MinContigPsramBytes = 640U * 480U * 2U;
constexpr size_t kRgb565ReservePsramBytes = kRgb565MinContigPsramBytes + 64U * 1024U;
constexpr size_t kJpegMinContigPsramBytes = 96U * 1024U;
constexpr size_t kJpegReservePsramBytes = 2U * 96U * 1024U + 32U * 1024U;

framesize_t FramesizeForMaxWidth(uint32_t max_width) {
    if (max_width < 480U) {
        return FRAMESIZE_QVGA;  // 320x240
    }
    if (max_width < 640U) {
        return FRAMESIZE_HVGA;  // 480x320
    }
    return FRAMESIZE_VGA;       // 640x480
}

camera_config_t BuildBaseConfig(bool rgb565) {
    camera_config_t cfg = {};
    cfg.pin_pwdn = static_cast<int>(chd_pins::kCamPwdn);
    cfg.pin_reset = static_cast<int>(chd_pins::kCamReset);
    cfg.pin_xclk = static_cast<int>(chd_pins::kCamXclk);
    cfg.pin_sccb_sda = -1;  // Reuse shared I2C1 master bus (sccb-ng.c)
    cfg.pin_sccb_scl = -1;
    cfg.sccb_i2c_port = chd_pins::kCamI2cPort;
    cfg.pin_d7 = static_cast<int>(chd_pins::kCamD7);
    cfg.pin_d6 = static_cast<int>(chd_pins::kCamD6);
    cfg.pin_d5 = static_cast<int>(chd_pins::kCamD5);
    cfg.pin_d4 = static_cast<int>(chd_pins::kCamD4);
    cfg.pin_d3 = static_cast<int>(chd_pins::kCamD3);
    cfg.pin_d2 = static_cast<int>(chd_pins::kCamD2);
    cfg.pin_d1 = static_cast<int>(chd_pins::kCamD1);
    cfg.pin_d0 = static_cast<int>(chd_pins::kCamD0);
    cfg.pin_vsync = static_cast<int>(chd_pins::kCamVsync);
    cfg.pin_href = static_cast<int>(chd_pins::kCamHref);
    cfg.pin_pclk = static_cast<int>(chd_pins::kCamPclk);
    cfg.xclk_freq_hz = chd_pins::kCamXclkFreqHz;
    cfg.ledc_timer = chd_pins::kCamLedcTimer;
    cfg.ledc_channel = chd_pins::kCamLedcChannel;
    cfg.frame_size = FRAMESIZE_VGA;
    cfg.fb_location = CAMERA_FB_IN_PSRAM;
    if (rgb565) {
        cfg.pixel_format = PIXFORMAT_RGB565;
        cfg.fb_count = 1;
        cfg.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
        cfg.jpeg_buffer_size = 0;
    } else {
        cfg.pixel_format = PIXFORMAT_JPEG;
        cfg.jpeg_quality = kCameraDefaultQuality;
        cfg.fb_count = 2;
        cfg.grab_mode = CAMERA_GRAB_LATEST;
        cfg.jpeg_buffer_size = 96 * 1024;
    }
    return cfg;
}
}  // namespace

ChdCamera::~ChdCamera() {
    Deinit();
}

void ChdCamera::AcquirePsramReserveLocked() {
    if (psram_reserve_ != nullptr || !ready_.load(std::memory_order_acquire)) {
        return;
    }
    const size_t reserve_bytes =
        is_rgb565_ ? kRgb565ReservePsramBytes : kJpegReservePsramBytes;
    void* block = heap_caps_malloc(reserve_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (block != nullptr) {
        psram_reserve_ = block;
        psram_reserve_bytes_ = reserve_bytes;
    } else {
        ESP_LOGW(kTag,
                 "PSRAM reserve (%u B) unavailable (largest_free=%u B); capture will rely on free pool",
                 static_cast<unsigned>(reserve_bytes),
                 static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)));
    }
}

void ChdCamera::ReleasePsramReserveLocked() {
    if (psram_reserve_ != nullptr) {
        heap_caps_free(psram_reserve_);
        psram_reserve_ = nullptr;
        psram_reserve_bytes_ = 0;
    }
}

bool ChdCamera::PowerUpLocked(bool allow_probe_fallback) {
    if (active_) {
        return true;
    }
    // Pause FT6336/IMU I2C1 polling & bus-reset, then serialize against codec I2C1
    // during esp_camera_init() / SCCB probing to avoid ESP-IDF 6.1 lockless I2C1 races.
    SharedI2c1PollPauseGuard poll_pause;
    SharedI2c1AccessGuard i2c_access;

    ReleasePsramReserveLocked();
    if (!allow_probe_fallback) {
        const size_t min_contig =
            is_rgb565_ ? kRgb565MinContigPsramBytes : kJpegMinContigPsramBytes;
        const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
        if (largest < min_contig) {
            ESP_LOGW(kTag,
                     "Camera wake skipped (fail-closed): largest contiguous PSRAM=%u B < %u B",
                     static_cast<unsigned>(largest), static_cast<unsigned>(min_contig));
            AcquirePsramReserveLocked();
            return false;
        }
    }

    camera_config_t cfg = BuildBaseConfig(is_rgb565_);
    esp_err_t err = esp_camera_init(&cfg);
    if (err == ESP_ERR_NOT_SUPPORTED && allow_probe_fallback && !is_rgb565_) {
        // GC0308 / GC2145 lack native JPEG; fall back once to RGB565 and encode via fmt2jpg().
        ESP_LOGI(kTag, "Sensor lacks native JPEG; retrying PIXFORMAT_RGB565 (GC0308/GC2145)");
        cfg = BuildBaseConfig(true);
        err = esp_camera_init(&cfg);
    }
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "Camera power-up failed (err=0x%x, largest_psram=%u B)",
                 static_cast<unsigned>(err),
                 static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)));
        AcquirePsramReserveLocked();
        return false;
    }

    sensor_t* s = esp_camera_sensor_get();
    if (s == nullptr) {
        esp_camera_deinit();
        AcquirePsramReserveLocked();
        return false;
    }

    if (s->id.PID == OV3660_PID) {
        if (s->set_brightness != nullptr) {
            s->set_brightness(s, 1);
        }
        if (s->set_saturation != nullptr) {
            s->set_saturation(s, -2);
        }
    }

    is_rgb565_ = (s->pixformat == PIXFORMAT_RGB565);
    sensor_pid_ = static_cast<uint16_t>(s->id.PID);
    if (sensor_name_.empty()) {
        camera_sensor_info_t* info = esp_camera_sensor_get_info(&s->id);
        sensor_name_ = (info != nullptr && info->name != nullptr) ? info->name : "unknown";
    }
    active_ = true;
    has_applied_flip_ = false;
    ApplyEffectiveFlipLocked();
    return true;
}

void ChdCamera::EnterStandbyLocked() {
    if (!active_) {
        return;
    }
    {
        SharedI2c1PollPauseGuard poll_pause;
        SharedI2c1AccessGuard i2c_access;
        esp_camera_deinit();
        active_ = false;
        has_applied_flip_ = false;
        // Allow shared I2C1 bus & GC2145 SCCB pins to settle briefly after stopping XCLK.
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    // Re-claim contiguous PSRAM reservation immediately while heap is unfragmented.
    if (ready_.load(std::memory_order_acquire)) {
        AcquirePsramReserveLocked();
    }
}

bool ChdCamera::Init(bool initial_flip, bool screen_rotated_180) {
    std::lock_guard<std::mutex> lock(cam_mutex_);
    if (ready_.load(std::memory_order_acquire)) {
        return true;
    }

    cam_flip_.store(initial_flip, std::memory_order_relaxed);
    screen_rotated_180_ = screen_rotated_180;
    has_applied_flip_ = false;
    is_rgb565_ = false;
    sensor_pid_ = 0;
    sensor_name_.clear();

    if (!PowerUpLocked(/*allow_probe_fallback=*/true)) {
        ESP_LOGW(kTag, "Camera not detected; continuing in degraded mode");
        ready_.store(false, std::memory_order_release);
        return false;
    }

    ready_.store(true, std::memory_order_release);
    ESP_LOGI(kTag,
             "Camera ready: sensor=%s pid=0x%04x mode=%s flip=%d rot180=%d (entering idle standby)",
             sensor_name_.c_str(), static_cast<unsigned>(sensor_pid_),
             is_rgb565_ ? "RGB565->JPEG" : "JPEG", initial_flip ? 1 : 0,
             screen_rotated_180_ ? 1 : 0);

    // Stop 16 MHz XCLK + DVP DMA and pin contiguous PSRAM reservation until capture.
    EnterStandbyLocked();
    return true;
}

void ChdCamera::Deinit() {
    std::lock_guard<std::mutex> lock(cam_mutex_);
    ready_.store(false, std::memory_order_release);
    EnterStandbyLocked();
    ReleasePsramReserveLocked();
    sensor_name_.clear();
    is_rgb565_ = false;
    sensor_pid_ = 0;
    has_applied_flip_ = false;
    ESP_LOGI(kTag, "Camera deinitialized");
}

std::string ChdCamera::sensor_name() const {
    std::lock_guard<std::mutex> lock(cam_mutex_);
    return sensor_name_;
}

void ChdCamera::ApplyEffectiveFlipLocked() {
    if (!active_) {
        return;
    }
    const bool effective = (cam_flip_.load(std::memory_order_relaxed) != screen_rotated_180_);
    if (has_applied_flip_ && effective == applied_effective_flip_) {
        return;
    }
    sensor_t* s = esp_camera_sensor_get();
    if (s == nullptr) {
        return;
    }
    const int val = effective ? 1 : 0;
    if (s->set_vflip != nullptr) {
        s->set_vflip(s, val);
    }
    if (s->set_hmirror != nullptr) {
        s->set_hmirror(s, val);
    }
    applied_effective_flip_ = effective;
    has_applied_flip_ = true;
}

bool ChdCamera::SetFlipped(bool flipped) {
    std::lock_guard<std::mutex> lock(cam_mutex_);
    cam_flip_.store(flipped, std::memory_order_relaxed);
    has_applied_flip_ = false;
    if (active_) {
        SharedI2c1PollPauseGuard poll_pause;
        SharedI2c1AccessGuard i2c_access;
        ApplyEffectiveFlipLocked();
    }
    return ready_.load(std::memory_order_acquire);
}

void ChdCamera::SetScreenRotated180(bool rotated_180) {
    std::lock_guard<std::mutex> lock(cam_mutex_);
    if (screen_rotated_180_ == rotated_180) {
        return;
    }
    screen_rotated_180_ = rotated_180;
    has_applied_flip_ = false;
    if (active_) {
        SharedI2c1PollPauseGuard poll_pause;
        SharedI2c1AccessGuard i2c_access;
        ApplyEffectiveFlipLocked();
    }
}

bool ChdCamera::CaptureJpeg(uint32_t max_width,
                            uint8_t quality,
                            std::vector<uint8_t>* out_jpeg,
                            uint16_t* out_w,
                            uint16_t* out_h,
                            std::string* out_err) {
    if (out_jpeg == nullptr || out_w == nullptr || out_h == nullptr) {
        if (out_err != nullptr) {
            *out_err = "invalid_output_args";
        }
        return false;
    }
    out_jpeg->clear();
    *out_w = 0;
    *out_h = 0;

    std::lock_guard<std::mutex> lock(cam_mutex_);
    if (!ready_.load(std::memory_order_acquire)) {
        if (out_err != nullptr) {
            *out_err = "camera_not_available";
        }
        return false;
    }

    // Hold shared I2C1 poll-pause across active DVP capture + standby teardown so
    // FT6336/IMU never poll or reset I2C1 while camera SCCB/16 MHz XCLK is live.
    SharedI2c1PollPauseGuard capture_poll_pause;

    if (!PowerUpLocked(/*allow_probe_fallback=*/false)) {
        if (out_err != nullptr) {
            *out_err = "camera_wake_failed";
        }
        return false;
    }
    struct StandbyGuard {
        ChdCamera* cam;
        ~StandbyGuard() { cam->EnterStandbyLocked(); }
    } standby_guard{this};

    // Allow brief sensor AE/AWB ramp after cold wake from standby.
    vTaskDelay(pdMS_TO_TICKS(60));

    sensor_t* s = esp_camera_sensor_get();
    if (s == nullptr) {
        if (out_err != nullptr) {
            *out_err = "camera_sensor_missing";
        }
        return false;
    }

    const uint32_t clamped_w =
        std::clamp(max_width, kCameraMinMaxWidth, kCameraMaxMaxWidth);
    const uint8_t clamped_q =
        std::clamp(quality, kCameraMinQuality, kCameraMaxQuality);

    if (!is_rgb565_) {
        framesize_t target_fs = FramesizeForMaxWidth(clamped_w);
        uint8_t target_q = clamped_q;
        bool ok = false;

        for (int attempt = 0; attempt < 3; ++attempt) {
            if ((s->set_framesize != nullptr && s->status.framesize != target_fs) ||
                (s->set_quality != nullptr && s->status.quality != target_q)) {
                SharedI2c1AccessGuard i2c_access;
                if (s->set_framesize != nullptr && s->status.framesize != target_fs) {
                    s->set_framesize(s, target_fs);
                }
                if (s->set_quality != nullptr && s->status.quality != target_q) {
                    s->set_quality(s, target_q);
                }
            }
            // Discard 2 warmup frames after wake so AE/AWB and geometry reflect current settings.
            for (int w = 0; w < 2; ++w) {
                if (camera_fb_t* stale = esp_camera_fb_get(); stale != nullptr) {
                    esp_camera_fb_return(stale);
                }
            }
            camera_fb_t* fb = esp_camera_fb_get();
            if (fb == nullptr) {
                if (out_err != nullptr) {
                    *out_err = "camera_capture_failed";
                }
                return false;
            }
            const bool valid_soi =
                (fb->len >= 24 && fb->buf != nullptr && fb->buf[0] == 0xFF && fb->buf[1] == 0xD8);
            const bool within_cap = (fb->len <= kMaxRawJpegBytes);
            if (valid_soi && within_cap) {
                out_jpeg->assign(fb->buf, fb->buf + fb->len);
                *out_w = static_cast<uint16_t>(fb->width);
                *out_h = static_cast<uint16_t>(fb->height);
                esp_camera_fb_return(fb);
                ok = true;
                break;
            }
            const bool too_large = (fb->len > kMaxRawJpegBytes);
            esp_camera_fb_return(fb);
            if (!too_large) {
                if (out_err != nullptr) {
                    *out_err = "camera_invalid_jpeg";
                }
                return false;
            }
            if (attempt == 0) {
                target_q = std::max<uint8_t>(target_q, 24);
            } else {
                target_fs = FRAMESIZE_QVGA;
                target_q = std::max<uint8_t>(target_q, 32);
            }
        }
        if (!ok) {
            if (out_err != nullptr) {
                *out_err = "camera_frame_too_large";
            }
            return false;
        }
        return true;
    }

    // GC0308 / GC2145 RGB565 path: keep sensor at FRAMESIZE_VGA to preserve RGB DMA descriptor sizing.
    // Discard 3 warmup frames after wake from standby so AE/AWB settles cleanly.
    for (int i = 0; i < 3; ++i) {
        if (camera_fb_t* stale = esp_camera_fb_get(); stale != nullptr) {
            esp_camera_fb_return(stale);
        }
    }
    camera_fb_t* fb = esp_camera_fb_get();
    if (fb == nullptr) {
        if (out_err != nullptr) {
            *out_err = "camera_capture_failed";
        }
        return false;
    }

    // Invert esp32-camera quality (4..63, lower=better) -> jpge quality (1..100, higher=better).
    const int initial_jpge_q =
        std::clamp(102 - static_cast<int>(clamped_q), 40, 92);
    const int qualities[3] = {
        initial_jpge_q,
        std::min(initial_jpge_q, 45),
        std::min(initial_jpge_q, 28),
    };

    bool encoded = false;
    std::string encode_err = "camera_jpeg_encode_failed";
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (attempt > 0 && qualities[attempt] == qualities[attempt - 1]) {
            continue;
        }
        uint8_t* jpg_buf = nullptr;
        size_t jpg_len = 0;
        const bool ok = fmt2jpg(fb->buf, fb->len, static_cast<uint16_t>(fb->width),
                                static_cast<uint16_t>(fb->height), PIXFORMAT_RGB565,
                                static_cast<uint8_t>(qualities[attempt]), &jpg_buf, &jpg_len);
        if (ok && jpg_buf != nullptr) {
            if (jpg_len >= 24 && jpg_len <= kMaxRawJpegBytes && jpg_buf[0] == 0xFF &&
                jpg_buf[1] == 0xD8) {
                out_jpeg->assign(jpg_buf, jpg_buf + jpg_len);
                *out_w = static_cast<uint16_t>(fb->width);
                *out_h = static_cast<uint16_t>(fb->height);
                free(jpg_buf);
                encoded = true;
                break;
            }
            if (jpg_len > kMaxRawJpegBytes) {
                encode_err = "camera_frame_too_large";
            }
            free(jpg_buf);
        }
    }

    esp_camera_fb_return(fb);
    if (!encoded) {
        if (out_err != nullptr) {
            *out_err = encode_err;
        }
        return false;
    }
    return true;
}

}  // namespace hm

#endif  // CONFIG_HM_BOARD_CHD_BOX_LCD35
