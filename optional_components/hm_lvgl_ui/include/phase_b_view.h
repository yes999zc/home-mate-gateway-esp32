// SPDX-License-Identifier: AGPL-3.0-only
// Internal modular view contract & strict PSRAM asset helpers for PhaseBDisplay.

#ifndef HM_LVGL_UI_PHASE_B_VIEW_H_
#define HM_LVGL_UI_PHASE_B_VIEW_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <esp_heap_caps.h>
#include <lvgl.h>
#include <memory>
#include <src/misc/cache/instance/lv_image_cache.h>
#include <string>

#include "display_image_decoder.h"
#include "protocol/image_validator.h"
#include "ui/display_interface.h"
#include "ui/five_screen_state.h"
#include "ui/server_link_ui.h"
#include "ui/weather_client.h"
#include "xiaorui_asset_anchors.h"

namespace hm {

struct PhaseBStateSnapshot {
    uint64_t now_ms = 0;
    std::string assistant_state = "idle";
    ServerLinkVisual link_visual = ServerLinkVisual::kOffline;
    bool muted = false;
    bool mute_synced = false;
    DisplayTelemetry telemetry;
    bool camera_ready = false;
    bool camera_flipped = false;
    std::string camera_sensor_name;
    uint8_t brightness_pct = 60;
    bool backlight_dimmed = false;
    int volume_pct = 65;
    std::array<uint8_t, 8> audio_bands{};
    uint8_t audio_energy = 0;
    bool audio_from_playback = false;
    std::string subtitle_visible;
    bool subtitle_active = false;
    bool rotated_180 = false;
    WeatherData weather;
};

class PhaseBViewHost {
public:
    virtual ~PhaseBViewHost() = default;

    virtual const lv_font_t* ActiveFont() const = 0;
    virtual bool ResolveAsset(const char* filename, const void** out_ptr, size_t* out_size) const = 0;
    virtual uint64_t CurrentNowMs() const = 0;

    virtual XiaoRuiPersonaController& Persona() = 0;
    virtual PomodoroController& Pomodoro() = 0;
    virtual FlappyXiaoRuiGame& FlappyGame() = 0;
    virtual TiltStarGame& TiltGame() = 0;

    virtual bool WasSwipe() const = 0;
    virtual bool IsInTouchBootGuard() const = 0;

    virtual void NotifyTouchActivity() = 0;
    virtual void RequestMuteToggle() = 0;
    virtual void RequestCameraCapture() = 0;
    virtual void RequestBrightnessCycle() = 0;
    virtual void RequestVolumeStep(int delta) = 0;
    virtual void RequestCameraFlipToggle(bool flipped) = 0;
    virtual void RequestActionTap() = 0;
    virtual void SetGameImuFlags(bool fast_imu, bool lock_rot) = 0;
};

// Manages a single RGB565 background JPEG in PSRAM; frees and drops LVGL cache on unload.
struct ManagedRgb565Background {
    uint8_t* buf = nullptr;
    lv_image_dsc_t dsc = {};
    lv_obj_t* img_obj = nullptr;
    std::string loaded_name;

    bool LoadJpeg(PhaseBViewHost* host, const char* filename, lv_obj_t* target_img) {
        if (host == nullptr || filename == nullptr || target_img == nullptr) {
            return false;
        }
        img_obj = target_img;
        if (loaded_name == filename && buf != nullptr) {
            return true;
        }
        const void* ptr = nullptr;
        size_t sz = 0;
        if (!host->ResolveAsset(filename, &ptr, &sz) || ptr == nullptr || sz == 0) {
            return false;
        }
        const auto* bytes = static_cast<const uint8_t*>(ptr);
        const ValidatedImage meta = ValidateDisplayImage(bytes, sz);
        if (!meta.ok || meta.format != ImageFormat::kJpegBaseline) {
            return false;
        }
        // Unload old background BEFORE allocating the new buffer so PSRAM stays bounded.
        Unload(false);
        DecodedRgb565Image dec;
        if (!DecodeJpegToRgb565Unlocked(bytes, sz, meta, &dec)) {
            return false;
        }
        buf = dec.rgb565_buf;
        std::memset(&dsc, 0, sizeof(dsc));
        dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        dsc.header.w = dec.width;
        dsc.header.h = dec.height;
        dsc.header.stride = dec.width * 2U;
        dsc.data = buf;
        dsc.data_size = dec.byte_size;
        loaded_name = filename;
        lv_image_set_src(img_obj, &dsc);
        return true;
    }

    void Unload(bool clear_obj_ptr = true) {
        if (img_obj != nullptr) {
            lv_image_set_src(img_obj, nullptr);
        }
        lv_image_cache_drop(&dsc);
        if (buf != nullptr) {
            heap_caps_free(buf);
            buf = nullptr;
        }
        std::memset(&dsc, 0, sizeof(dsc));
        loaded_name.clear();
        if (clear_obj_ptr) {
            img_obj = nullptr;
        }
    }
};

// Manages a single RGB565A8 sprite PNG in PSRAM; frees old sprite + drops LVGL cache BEFORE
// decoding the replacement so only 1 pose and 1 diff reside in PSRAM at any moment.
struct ManagedRgb565A8Sprite {
    uint8_t* buf = nullptr;
    lv_image_dsc_t dsc = {};
    lv_obj_t* img_obj = nullptr;
    std::string loaded_name;

    bool LoadPng(PhaseBViewHost* host, const char* filename, lv_obj_t* target_img) {
        if (host == nullptr || filename == nullptr || target_img == nullptr) {
            return false;
        }
        img_obj = target_img;
        if (loaded_name == filename && buf != nullptr) {
            lv_obj_remove_flag(img_obj, LV_OBJ_FLAG_HIDDEN);
            return true;
        }
        const void* ptr = nullptr;
        size_t sz = 0;
        if (!host->ResolveAsset(filename, &ptr, &sz) || ptr == nullptr || sz == 0) {
            return false;
        }
        // Evict previous pose/diff buffer & cache entry BEFORE decoding replacement.
        Unload(false);
        DecodedRgb565A8Image dec;
        std::string err;
        if (!DecodePngToRgb565A8Locked(static_cast<const uint8_t*>(ptr), sz, &dec, &err)) {
            return false;
        }
        buf = dec.rgb565a8_buf;
        std::memset(&dsc, 0, sizeof(dsc));
        dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        dsc.header.cf = LV_COLOR_FORMAT_RGB565A8;
        dsc.header.w = dec.width;
        dsc.header.h = dec.height;
        dsc.header.stride = dec.stride;
        dsc.data = buf;
        dsc.data_size = dec.byte_size;
        loaded_name = filename;
        lv_image_set_src(img_obj, &dsc);
        lv_obj_remove_flag(img_obj, LV_OBJ_FLAG_HIDDEN);
        return true;
    }

    void HideOnly() {
        if (img_obj != nullptr) {
            lv_obj_add_flag(img_obj, LV_OBJ_FLAG_HIDDEN);
        }
    }

    void HideAndUnload(bool clear_obj_ptr = false) {
        if (img_obj != nullptr) {
            lv_obj_add_flag(img_obj, LV_OBJ_FLAG_HIDDEN);
        }
        Unload(clear_obj_ptr);
    }

    void Unload(bool clear_obj_ptr = true) {
        if (img_obj != nullptr) {
            lv_image_set_src(img_obj, nullptr);
        }
        lv_image_cache_drop(&dsc);
        if (buf != nullptr) {
            heap_caps_free(buf);
            buf = nullptr;
        }
        std::memset(&dsc, 0, sizeof(dsc));
        loaded_name.clear();
        if (clear_obj_ptr) {
            img_obj = nullptr;
        }
    }
};

// Bounded LRU cache of small RGB565A8 face-diff sprites (~11 KB each, max 4 slots = ~44 KB)
// so blink and lip-sync transitions never block taskLVGL with synchronous lodepng decodes.
// Every slot is evicted & freed cleanly on OnHide().
template <size_t kCapacity = 4>
struct ManagedRgb565A8SpriteCache {
    struct Entry {
        uint8_t* buf = nullptr;
        lv_image_dsc_t dsc = {};
        std::string name;
        uint32_t last_use = 0;
    };

    std::array<Entry, kCapacity> entries_{};
    lv_obj_t* img_obj_ = nullptr;
    uint32_t use_clock_ = 0;
    int active_idx_ = -1;

    bool ShowPng(PhaseBViewHost* host, const char* filename, lv_obj_t* target_img) {
        if (host == nullptr || filename == nullptr || target_img == nullptr) {
            return false;
        }
        img_obj_ = target_img;
        ++use_clock_;

        for (size_t i = 0; i < kCapacity; ++i) {
            if (entries_[i].buf != nullptr && entries_[i].name == filename) {
                entries_[i].last_use = use_clock_;
                if (active_idx_ != static_cast<int>(i)) {
                    lv_image_set_src(img_obj_, &entries_[i].dsc);
                    active_idx_ = static_cast<int>(i);
                }
                lv_obj_remove_flag(img_obj_, LV_OBJ_FLAG_HIDDEN);
                return true;
            }
        }

        // Pick an empty slot or evict least-recently-used slot BEFORE decoding.
        size_t slot = 0;
        uint32_t oldest = UINT32_MAX;
        for (size_t i = 0; i < kCapacity; ++i) {
            if (entries_[i].buf == nullptr) {
                slot = i;
                break;
            }
            if (entries_[i].last_use < oldest) {
                oldest = entries_[i].last_use;
                slot = i;
            }
        }
        if (entries_[slot].buf != nullptr) {
            if (active_idx_ == static_cast<int>(slot) && img_obj_ != nullptr) {
                lv_image_set_src(img_obj_, nullptr);
                active_idx_ = -1;
            }
            lv_image_cache_drop(&entries_[slot].dsc);
            heap_caps_free(entries_[slot].buf);
            entries_[slot] = Entry{};
        }

        const void* ptr = nullptr;
        size_t sz = 0;
        if (!host->ResolveAsset(filename, &ptr, &sz) || ptr == nullptr || sz == 0) {
            return false;
        }
        DecodedRgb565A8Image dec;
        std::string err;
        if (!DecodePngToRgb565A8Locked(static_cast<const uint8_t*>(ptr), sz, &dec, &err)) {
            return false;
        }
        Entry& e = entries_[slot];
        e.buf = dec.rgb565a8_buf;
        std::memset(&e.dsc, 0, sizeof(e.dsc));
        e.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        e.dsc.header.cf = LV_COLOR_FORMAT_RGB565A8;
        e.dsc.header.w = dec.width;
        e.dsc.header.h = dec.height;
        e.dsc.header.stride = dec.stride;
        e.dsc.data = e.buf;
        e.dsc.data_size = dec.byte_size;
        e.name = filename;
        e.last_use = use_clock_;

        lv_image_set_src(img_obj_, &e.dsc);
        active_idx_ = static_cast<int>(slot);
        lv_obj_remove_flag(img_obj_, LV_OBJ_FLAG_HIDDEN);
        return true;
    }

    void HideOnly() {
        if (img_obj_ != nullptr) {
            lv_obj_add_flag(img_obj_, LV_OBJ_FLAG_HIDDEN);
        }
    }

    void UnloadAll(bool clear_obj_ptr = true) {
        if (img_obj_ != nullptr) {
            lv_image_set_src(img_obj_, nullptr);
        }
        for (size_t i = 0; i < kCapacity; ++i) {
            lv_image_cache_drop(&entries_[i].dsc);
            if (entries_[i].buf != nullptr) {
                heap_caps_free(entries_[i].buf);
                entries_[i].buf = nullptr;
            }
            std::memset(&entries_[i].dsc, 0, sizeof(entries_[i].dsc));
            entries_[i].name.clear();
            entries_[i].last_use = 0;
        }
        active_idx_ = -1;
        if (clear_obj_ptr) {
            img_obj_ = nullptr;
        }
    }
};

class PhaseBView {
public:
    virtual ~PhaseBView() = default;

    virtual void OnShow(lv_obj_t* parent, PhaseBViewHost* host, const PhaseBStateSnapshot& snap) = 0;
    virtual void OnHide() = 0;
    virtual void OnFastTick(const PhaseBStateSnapshot& snap) { (void)snap; }
    virtual void OnSlowTick(const PhaseBStateSnapshot& snap) { (void)snap; }
    virtual void OnStateChanged(const PhaseBStateSnapshot& snap) { (void)snap; }
    virtual void OnFontChanged(const lv_font_t* font) { (void)font; }
    virtual void OnImuSample(int16_t ax_mg, int16_t ay_mg, int16_t az_mg, bool rotated_180) {
        (void)ax_mg;
        (void)ay_mg;
        (void)az_mg;
        (void)rotated_180;
    }
};

std::unique_ptr<PhaseBView> CreateAnimeTheaterView();
std::unique_ptr<PhaseBView> CreateAnimePopView();
std::unique_ptr<PhaseBView> CreatePaperClockView();
std::unique_ptr<PhaseBView> CreateCyberDeckView();
std::unique_ptr<PhaseBView> CreateArcadeLabView();

}  // namespace hm

#endif  // HM_LVGL_UI_PHASE_B_VIEW_H_
