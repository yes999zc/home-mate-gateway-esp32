// SPDX-License-Identifier: AGPL-3.0-only
// Eager PNG & Baseline JPEG -> PSRAM RGB565 decoder implementation.

#include "display_image_decoder.h"

#include <algorithm>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <lvgl.h>

#define LODEPNG_NO_COMPILE_CPP
#include <src/libs/lodepng/lodepng.h>
#include <src/libs/tjpgd/tjpgd.h>

namespace hm {

namespace {
constexpr const char* kTag = "HM_IMG_DEC";
constexpr size_t kTjpgdWorkbufSize = 4096;

inline uint16_t PackRgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((static_cast<uint16_t>(r) & 0xF8U) << 8) |
                                 ((static_cast<uint16_t>(g) & 0xFCU) << 3) |
                                 (static_cast<uint16_t>(b) >> 3));
}

struct JpegMemCtx {
    const uint8_t* src = nullptr;
    size_t len = 0;
    size_t pos = 0;
    uint16_t* dst_rgb565 = nullptr;
    uint32_t dst_w = 0;
    uint32_t dst_h = 0;
};

size_t JpegMemInput(JDEC* jd, uint8_t* buff, size_t ndata) {
    auto* ctx = static_cast<JpegMemCtx*>(jd->device);
    if (ctx == nullptr || ctx->pos >= ctx->len) {
        return 0;
    }
    const size_t avail = ctx->len - ctx->pos;
    const size_t n = std::min(ndata, avail);
    if (buff != nullptr && n > 0) {
        std::memcpy(buff, ctx->src + ctx->pos, n);
    }
    ctx->pos += n;
    return n;
}

int JpegRgb565Output(JDEC* jd, void* bitmap, JRECT* rect) {
    auto* ctx = static_cast<JpegMemCtx*>(jd->device);
    if (ctx == nullptr || ctx->dst_rgb565 == nullptr || bitmap == nullptr || rect == nullptr) {
        return 0;
    }
    const uint8_t* p = static_cast<const uint8_t*>(bitmap);
    const uint32_t rect_w = static_cast<uint32_t>(rect->right - rect->left + 1);
    for (uint32_t y = rect->top; y <= rect->bottom; ++y) {
        if (y >= ctx->dst_h) {
            p += rect_w * 3;
            continue;
        }
        uint16_t* row = ctx->dst_rgb565 + y * ctx->dst_w;
        for (uint32_t x = rect->left; x <= rect->right; ++x) {
            // LVGL's tjpgd (JD_FORMAT == 0) emits B, G, R bytes per pixel.
            const uint8_t b = p[0];
            const uint8_t g = p[1];
            const uint8_t r = p[2];
            p += 3;
            if (x < ctx->dst_w) {
                row[x] = PackRgb565(r, g, b);
            }
        }
    }
    return 1;
}

uint8_t* AllocPsramRgb565(uint32_t w, uint32_t h, uint32_t* out_bytes) {
    const uint32_t bytes = w * h * 2U;
    uint8_t* buf = static_cast<uint8_t*>(
        heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (buf == nullptr) {
        return nullptr;
    }
    if (out_bytes != nullptr) {
        *out_bytes = bytes;
    }
    return buf;
}

bool DecodePngToRgb565(const uint8_t* data, size_t len, const ValidatedImage& meta,
                       DecodedRgb565Image* out, const char** err_out) {
    lv_draw_buf_t* decoded = nullptr;
    unsigned w = 0;
    unsigned h = 0;
    const unsigned rc =
        lodepng_decode32(reinterpret_cast<unsigned char**>(&decoded), &w, &h, data, len);
    if (rc != 0 || decoded == nullptr || decoded->data == nullptr) {
        if (decoded != nullptr) {
            lv_draw_buf_destroy(decoded);
        }
        if (err_out) *err_out = "lodepng decode failed";
        return false;
    }
    if (w == 0 || h == 0 || w > kDisplayImageMaxWidth || h > kDisplayImageMaxHeight ||
        w != meta.width || h != meta.height) {
        lv_draw_buf_destroy(decoded);
        if (err_out) *err_out = "decoded PNG dimensions mismatch";
        return false;
    }

    uint32_t byte_size = 0;
    uint8_t* rgb565_raw = AllocPsramRgb565(w, h, &byte_size);
    if (rgb565_raw == nullptr) {
        lv_draw_buf_destroy(decoded);
        if (err_out) *err_out = "PSRAM alloc failed for decoded PNG";
        return false;
    }

    auto* dst = reinterpret_cast<uint16_t*>(rgb565_raw);
    const uint8_t* src = decoded->data;
    const uint32_t stride = decoded->header.stride;
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* srow = src + y * stride;
        uint16_t* drow = dst + y * w;
        for (uint32_t x = 0; x < w; ++x) {
            // lodepng_decode32 emits R, G, B, A; composite onto black preview backdrop.
            const uint32_t a = srow[x * 4 + 3];
            const uint8_t r = static_cast<uint8_t>((srow[x * 4 + 0] * a) / 255U);
            const uint8_t g = static_cast<uint8_t>((srow[x * 4 + 1] * a) / 255U);
            const uint8_t b = static_cast<uint8_t>((srow[x * 4 + 2] * a) / 255U);
            drow[x] = PackRgb565(r, g, b);
        }
    }

    lv_draw_buf_destroy(decoded);
    out->rgb565_buf = rgb565_raw;
    out->width = w;
    out->height = h;
    out->byte_size = byte_size;
    return true;
}

bool DecodeJpegToRgb565(const uint8_t* data, size_t len, const ValidatedImage& meta,
                        DecodedRgb565Image* out, const char** err_out) {
    uint8_t* workbuf = static_cast<uint8_t*>(
        heap_caps_malloc(kTjpgdWorkbufSize, MALLOC_CAP_8BIT));
    if (workbuf == nullptr) {
        if (err_out) *err_out = "tjpgd workbuf alloc failed";
        return false;
    }

    JpegMemCtx ctx;
    ctx.src = data;
    ctx.len = len;
    ctx.pos = 0;

    JDEC jd = {};
    JRESULT rc = jd_prepare(&jd, JpegMemInput, workbuf, kTjpgdWorkbufSize, &ctx);
    if (rc != JDR_OK) {
        heap_caps_free(workbuf);
        if (err_out) *err_out = "tjpgd jd_prepare failed";
        return false;
    }
    if (jd.width == 0 || jd.height == 0 ||
        jd.width > kDisplayImageMaxWidth || jd.height > kDisplayImageMaxHeight ||
        jd.width != meta.width || jd.height != meta.height) {
        heap_caps_free(workbuf);
        if (err_out) *err_out = "decoded JPEG dimensions mismatch";
        return false;
    }

    uint32_t byte_size = 0;
    uint8_t* rgb565_raw = AllocPsramRgb565(jd.width, jd.height, &byte_size);
    if (rgb565_raw == nullptr) {
        heap_caps_free(workbuf);
        if (err_out) *err_out = "PSRAM alloc failed for decoded JPEG";
        return false;
    }

    ctx.dst_rgb565 = reinterpret_cast<uint16_t*>(rgb565_raw);
    ctx.dst_w = jd.width;
    ctx.dst_h = jd.height;

    rc = jd_decomp(&jd, JpegRgb565Output, 0);
    heap_caps_free(workbuf);
    if (rc != JDR_OK) {
        heap_caps_free(rgb565_raw);
        if (err_out) *err_out = "tjpgd jd_decomp failed";
        return false;
    }

    out->rgb565_buf = rgb565_raw;
    out->width = jd.width;
    out->height = jd.height;
    out->byte_size = byte_size;
    return true;
}

}  // namespace

bool DecodeDisplayImageToRgb565Locked(const uint8_t* data, size_t len, const ValidatedImage& meta,
                                      DecodedRgb565Image* out, const char** err_out) {
    if (out == nullptr || data == nullptr || !meta.ok) {
        if (err_out) *err_out = "invalid decode arguments";
        return false;
    }
    *out = DecodedRgb565Image{};
    if (meta.format == ImageFormat::kPng) {
        return DecodePngToRgb565(data, len, meta, out, err_out);
    }
    if (meta.format == ImageFormat::kJpegBaseline) {
        return DecodeJpegToRgb565(data, len, meta, out, err_out);
    }
    if (err_out) *err_out = "unsupported format";
    return false;
}

}  // namespace hm
