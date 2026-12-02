// SPDX-License-Identifier: AGPL-3.0-only
// Eager PNG (lodepng) & Baseline JPEG (tjpgd) -> PSRAM RGB565 decoder for DisplayImage.
//
// Decoding eagerly into a flat LV_COLOR_FORMAT_RGB565 PSRAM buffer eliminates:
//   1. LVGL 9 LV_COLOR_FORMAT_RAW fallback IntegerDivideByZero panics on malformed JPEGs.
//   2. Silent blank screens on valid-header / corrupt-body PNGs or JPEGs.
//   3. LVGL 9 tiled lv_tjpgd mosaic corruption whenever lv_image_set_scale != 256.
//   4. 16x per-strip JPEG re-decoding on 20-line SPI DMA display refreshes.

#ifndef HM_LVGL_UI_DISPLAY_IMAGE_DECODER_H_
#define HM_LVGL_UI_DISPLAY_IMAGE_DECODER_H_

#include <cstddef>
#include <cstdint>

#include "protocol/image_validator.h"

namespace hm {

struct DecodedRgb565Image {
    uint8_t* rgb565_buf = nullptr;  // Allocated via heap_caps_malloc (PSRAM); caller owns & frees
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t byte_size = 0;
};

// Decodes Baseline JPEG (`tjpgd`) purely via heap_caps_malloc with ZERO LVGL calls.
// Callers SHOULD invoke this BEFORE acquiring DisplayLockGuard so LVGL rendering is
// never frozen while decoding JPEGs.
bool DecodeJpegToRgb565Unlocked(const uint8_t* data, size_t len, const ValidatedImage& meta,
                                DecodedRgb565Image* out, const char** err_out = nullptr);

// Must be called while DisplayLockGuard is held (LVGL's patched lodepng allocates
// via LVGL's TLSF allocator).
bool DecodePngToRgb565Locked(const uint8_t* data, size_t len, const ValidatedImage& meta,
                             DecodedRgb565Image* out, const char** err_out = nullptr);

// Convenience dispatcher (requires DisplayLockGuard when meta.format == kPng).
bool DecodeDisplayImageToRgb565Locked(const uint8_t* data, size_t len, const ValidatedImage& meta,
                                      DecodedRgb565Image* out, const char** err_out = nullptr);

}  // namespace hm

#endif  // HM_LVGL_UI_DISPLAY_IMAGE_DECODER_H_
