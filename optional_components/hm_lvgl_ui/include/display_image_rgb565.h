// SPDX-License-Identifier: AGPL-3.0-only
// Pure C++ host-testable RGB565 pixel conversion & contain-scaling helpers for DisplayImage.

#ifndef HM_LVGL_UI_DISPLAY_IMAGE_RGB565_H_
#define HM_LVGL_UI_DISPLAY_IMAGE_RGB565_H_

#include <algorithm>
#include <cstdint>

namespace hm {

// Native little-endian RGB565 matching LVGL 9 LV_COLOR_FORMAT_RGB565 (R5 G6 B5).
inline uint16_t PackRgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((static_cast<uint16_t>(r) & 0xF8U) << 8) |
                                 ((static_cast<uint16_t>(g) & 0xFCU) << 3) |
                                 (static_cast<uint16_t>(b) >> 3));
}

// Convert tightly packed R,G,B,A pixels (as emitted by LVGL's lodepng_decode32, 4 * w bytes/row)
// into flat RGB565 composited onto the black full-screen preview backdrop.
inline void ConvertRgba8888ToRgb565OnBlack(const uint8_t* rgba,
                                           uint32_t width,
                                           uint32_t height,
                                           uint32_t src_stride_bytes,
                                           uint16_t* dst_rgb565) {
    if (rgba == nullptr || dst_rgb565 == nullptr || width == 0 || height == 0) {
        return;
    }
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* srow = rgba + static_cast<size_t>(y) * src_stride_bytes;
        uint16_t* drow = dst_rgb565 + static_cast<size_t>(y) * width;
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t a = srow[x * 4 + 3];
            const uint8_t r = static_cast<uint8_t>((srow[x * 4 + 0] * a) / 255U);
            const uint8_t g = static_cast<uint8_t>((srow[x * 4 + 1] * a) / 255U);
            const uint8_t b = static_cast<uint8_t>((srow[x * 4 + 2] * a) / 255U);
            drow[x] = PackRgb565(r, g, b);
        }
    }
}

// Convert tightly packed R,G,B,A pixels into LVGL 9 LV_COLOR_FORMAT_RGB565A8 planar layout:
//   [width * height * 2 bytes native little-endian RGB565][width * height bytes A8 alpha].
inline void ConvertRgba8888ToRgb565A8(const uint8_t* rgba,
                                      uint32_t width,
                                      uint32_t height,
                                      size_t src_stride_bytes,
                                      uint8_t* dst_rgb565a8) {
    if (rgba == nullptr || dst_rgb565a8 == nullptr || width == 0 || height == 0) {
        return;
    }
    const size_t pixel_count = static_cast<size_t>(width) * height;
    uint16_t* dst_rgb = reinterpret_cast<uint16_t*>(dst_rgb565a8);
    uint8_t* dst_a8 = dst_rgb565a8 + pixel_count * 2U;
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* srow = rgba + static_cast<size_t>(y) * src_stride_bytes;
        uint16_t* drow = dst_rgb + static_cast<size_t>(y) * width;
        uint8_t* arow = dst_a8 + static_cast<size_t>(y) * width;
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t r = srow[x * 4 + 0];
            const uint8_t g = srow[x * 4 + 1];
            const uint8_t b = srow[x * 4 + 2];
            const uint8_t a = srow[x * 4 + 3];
            drow[x] = PackRgb565(r, g, b);
            arow[x] = a;
        }
    }
}

// Compute bounded contain target size <= (max_out_w, max_out_h) preserving aspect ratio
// without upscaling images already <= (max_out_w, max_out_h).
inline void ComputeContainTargetSize(uint32_t src_w,
                                     uint32_t src_h,
                                     uint32_t max_out_w,
                                     uint32_t max_out_h,
                                     uint32_t* out_w,
                                     uint32_t* out_h) {
    if (out_w == nullptr || out_h == nullptr) {
        return;
    }
    if (src_w == 0 || src_h == 0 || max_out_w == 0 || max_out_h == 0) {
        *out_w = 0;
        *out_h = 0;
        return;
    }
    if (src_w <= max_out_w && src_h <= max_out_h) {
        *out_w = src_w;
        *out_h = src_h;
        return;
    }
    if (static_cast<uint64_t>(src_w) * max_out_h >= static_cast<uint64_t>(src_h) * max_out_w) {
        *out_w = max_out_w;
        *out_h = std::max<uint32_t>(
            1U, static_cast<uint32_t>((static_cast<uint64_t>(src_h) * max_out_w) / src_w));
    } else {
        *out_h = max_out_h;
        *out_w = std::max<uint32_t>(
            1U, static_cast<uint32_t>((static_cast<uint64_t>(src_w) * max_out_h) / src_h));
    }
}

// Blit a rectangular MCU tile emitted by LVGL's tjpgd (JD_FORMAT == 0 -> B, G, R bytes per pixel)
// into a flat RGB565 framebuffer with bounds clamping.
inline void BlitTjpgdBgr888RectToRgb565(const uint8_t* bgr_tile,
                                        uint32_t left,
                                        uint32_t top,
                                        uint32_t right,
                                        uint32_t bottom,
                                        uint16_t* dst_rgb565,
                                        uint32_t dst_w,
                                        uint32_t dst_h) {
    if (bgr_tile == nullptr || dst_rgb565 == nullptr || left > right || top > bottom) {
        return;
    }
    const uint8_t* p = bgr_tile;
    const uint32_t rect_w = right - left + 1U;
    for (uint32_t y = top; y <= bottom; ++y) {
        if (y >= dst_h) {
            p += rect_w * 3U;
            continue;
        }
        uint16_t* row = dst_rgb565 + static_cast<size_t>(y) * dst_w;
        for (uint32_t x = left; x <= right; ++x) {
            // LVGL's tjpgd (JD_FORMAT == 0) emits B, G, R bytes per pixel.
            const uint8_t b = p[0];
            const uint8_t g = p[1];
            const uint8_t r = p[2];
            p += 3;
            if (x < dst_w) {
                row[x] = PackRgb565(r, g, b);
            }
        }
    }
}

// Blit & nearest-sample downscale a rectangular MCU tile from source (src_w x src_h)
// directly into a target RGB565 buffer (dst_w x dst_h), avoiding oversized PSRAM allocation
// for VGA 640x480 camera shutter previews while JD_USE_SCALE == 0.
inline void BlitTjpgdBgr888RectScaledToRgb565(const uint8_t* bgr_tile,
                                              uint32_t left,
                                              uint32_t top,
                                              uint32_t right,
                                              uint32_t bottom,
                                              uint32_t src_w,
                                              uint32_t src_h,
                                              uint16_t* dst_rgb565,
                                              uint32_t dst_w,
                                              uint32_t dst_h) {
    if (bgr_tile == nullptr || dst_rgb565 == nullptr || left > right || top > bottom ||
        src_w == 0 || src_h == 0 || dst_w == 0 || dst_h == 0) {
        return;
    }
    if (src_w == dst_w && src_h == dst_h) {
        BlitTjpgdBgr888RectToRgb565(bgr_tile, left, top, right, bottom, dst_rgb565, dst_w, dst_h);
        return;
    }
    if (left >= src_w || top >= src_h) {
        return;
    }
    const uint32_t clamped_right = std::min(right, src_w - 1U);
    const uint32_t clamped_bottom = std::min(bottom, src_h - 1U);
    const uint32_t rect_w = right - left + 1U;

    const uint32_t dy_begin = static_cast<uint32_t>(
        (static_cast<uint64_t>(top) * dst_h + src_h - 1ULL) / src_h);
    const uint32_t dy_end = std::min<uint32_t>(
        dst_h, static_cast<uint32_t>(
                   ((static_cast<uint64_t>(clamped_bottom + 1U) * dst_h - 1ULL) / src_h) + 1ULL));
    const uint32_t dx_begin = static_cast<uint32_t>(
        (static_cast<uint64_t>(left) * dst_w + src_w - 1ULL) / src_w);
    const uint32_t dx_end = std::min<uint32_t>(
        dst_w, static_cast<uint32_t>(
                   ((static_cast<uint64_t>(clamped_right + 1U) * dst_w - 1ULL) / src_w) + 1ULL));

    for (uint32_t dy = dy_begin; dy < dy_end; ++dy) {
        const uint32_t sy = static_cast<uint32_t>((static_cast<uint64_t>(dy) * src_h) / dst_h);
        const uint8_t* srow = bgr_tile + static_cast<size_t>(sy - top) * rect_w * 3U;
        uint16_t* drow = dst_rgb565 + static_cast<size_t>(dy) * dst_w;
        for (uint32_t dx = dx_begin; dx < dx_end; ++dx) {
            const uint32_t sx = static_cast<uint32_t>((static_cast<uint64_t>(dx) * src_w) / dst_w);
            const uint8_t* px = srow + static_cast<size_t>(sx - left) * 3U;
            drow[dx] = PackRgb565(px[2], px[1], px[0]);
        }
    }
}

// Compute bounded LVGL 9 contain-scale (256 = 1.0x), clamped to [1, 4096] (up to 16x upscale)
// so tiny test images (e.g., 1x1) cannot overflow fixed-point transform math.
inline uint32_t ComputeContainImageScale(int32_t disp_w, int32_t disp_h,
                                         uint32_t img_w, uint32_t img_h) {
    if (disp_w <= 0 || disp_h <= 0 || img_w == 0 || img_h == 0) {
        return 256;
    }
    const int32_t sw = (disp_w * 256) / static_cast<int32_t>(img_w);
    const int32_t sh = (disp_h * 256) / static_cast<int32_t>(img_h);
    return static_cast<uint32_t>(std::clamp<int32_t>(std::min(sw, sh), 1, 4096));
}

}  // namespace hm

#endif  // HM_LVGL_UI_DISPLAY_IMAGE_RGB565_H_
