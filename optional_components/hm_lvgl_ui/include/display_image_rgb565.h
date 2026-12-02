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
