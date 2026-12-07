// SPDX-License-Identifier: AGPL-3.0-only
// Pure C++ host-testable RGB565 pixel conversion (with 4x4 Bayer ordered dithering)
// and bilinear contain-scaling helpers for DisplayImage & UI assets.

#ifndef HM_LVGL_UI_DISPLAY_IMAGE_RGB565_H_
#define HM_LVGL_UI_DISPLAY_IMAGE_RGB565_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace hm {

// Native little-endian RGB565 matching LVGL 9 LV_COLOR_FORMAT_RGB565 (R5 G6 B5).
inline uint16_t PackRgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((static_cast<uint16_t>(r) & 0xF8U) << 8) |
                                 ((static_cast<uint16_t>(g) & 0xFCU) << 3) |
                                 (static_cast<uint16_t>(b) >> 3));
}

// 4x4 Bayer ordered dithering into RGB565:
//   - Eliminates visible 16-bit color banding on smooth warm/skin gradients.
//   - Preserves exact RGB565 grid points (multiples of 8 for R/B, multiples of 4 for G)
//     as well as 0 and 255 endpoints with zero distortion.
inline uint16_t PackRgb565Dithered(uint8_t r, uint8_t g, uint8_t b, uint32_t x, uint32_t y) {
    static constexpr uint8_t kBayer4x4[4][4] = {
        {0, 8, 2, 10},
        {12, 4, 14, 6},
        {3, 11, 1, 9},
        {15, 7, 13, 5},
    };
    const uint32_t t = kBayer4x4[y & 3U][x & 3U];
    const uint32_t d_rb = t >> 1;  // 0..7
    const uint32_t d_g = t >> 2;   // 0..3
    const uint8_t rd = static_cast<uint8_t>(std::min<uint32_t>(255U, static_cast<uint32_t>(r) + d_rb));
    const uint8_t gd = static_cast<uint8_t>(std::min<uint32_t>(255U, static_cast<uint32_t>(g) + d_g));
    const uint8_t bd = static_cast<uint8_t>(std::min<uint32_t>(255U, static_cast<uint32_t>(b) + d_rb));
    return PackRgb565(rd, gd, bd);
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
            drow[x] = PackRgb565Dithered(r, g, b, x, y);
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
            drow[x] = PackRgb565Dithered(r, g, b, x, y);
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
// into a flat RGB565 framebuffer with Bayer dithering and bounds clamping.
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
                row[x] = PackRgb565Dithered(r, g, b, x, y);
            }
        }
    }
}

// Blit & 2x2 bilinearly downscale a rectangular MCU tile from source (src_w x src_h)
// directly into a target RGB565 buffer (dst_w x dst_h) with Bayer dithering, avoiding
// oversized PSRAM allocation and nearest-neighbor aliasing on VGA 640x480 camera previews.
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
        const uint64_t sy_fp = (static_cast<uint64_t>(dy) * src_h << 8) / dst_h;
        const uint32_t sy0 = std::clamp<uint32_t>(static_cast<uint32_t>(sy_fp >> 8), top, clamped_bottom);
        const uint32_t sy1 = std::min<uint32_t>(sy0 + 1U, clamped_bottom);
        const uint32_t wy1 = (sy1 == sy0) ? 0U : static_cast<uint32_t>(sy_fp & 0xFFU);
        const uint32_t wy0 = 256U - wy1;

        const uint8_t* row0 = bgr_tile + static_cast<size_t>(sy0 - top) * rect_w * 3U;
        const uint8_t* row1 = bgr_tile + static_cast<size_t>(sy1 - top) * rect_w * 3U;
        uint16_t* drow = dst_rgb565 + static_cast<size_t>(dy) * dst_w;

        for (uint32_t dx = dx_begin; dx < dx_end; ++dx) {
            const uint64_t sx_fp = (static_cast<uint64_t>(dx) * src_w << 8) / dst_w;
            const uint32_t sx0 = std::clamp<uint32_t>(static_cast<uint32_t>(sx_fp >> 8), left, clamped_right);
            const uint32_t sx1 = std::min<uint32_t>(sx0 + 1U, clamped_right);
            const uint32_t wx1 = (sx1 == sx0) ? 0U : static_cast<uint32_t>(sx_fp & 0xFFU);
            const uint32_t wx0 = 256U - wx1;

            const uint8_t* p00 = row0 + static_cast<size_t>(sx0 - left) * 3U;
            const uint8_t* p10 = row0 + static_cast<size_t>(sx1 - left) * 3U;
            const uint8_t* p01 = row1 + static_cast<size_t>(sx0 - left) * 3U;
            const uint8_t* p11 = row1 + static_cast<size_t>(sx1 - left) * 3U;

            const uint32_t w00 = wx0 * wy0;
            const uint32_t w10 = wx1 * wy0;
            const uint32_t w01 = wx0 * wy1;
            const uint32_t w11 = wx1 * wy1;

            const uint8_t b = static_cast<uint8_t>(
                (p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11 + 32768U) >> 16);
            const uint8_t g = static_cast<uint8_t>(
                (p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11 + 32768U) >> 16);
            const uint8_t r = static_cast<uint8_t>(
                (p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11 + 32768U) >> 16);
            drow[dx] = PackRgb565Dithered(r, g, b, dx, dy);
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
