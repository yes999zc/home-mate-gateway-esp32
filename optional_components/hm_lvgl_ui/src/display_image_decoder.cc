// SPDX-License-Identifier: AGPL-3.0-only
// Eager PNG & Baseline JPEG -> PSRAM RGB565 decoder implementation.

#include "display_image_decoder.h"

#include <algorithm>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <lvgl.h>

#include "display_image_rgb565.h"

#define LODEPNG_NO_COMPILE_CPP
#include <src/libs/lodepng/lodepng.h>
#include <src/libs/tjpgd/tjpgd.h>

namespace hm {

namespace {
constexpr const char* kTag = "HM_IMG_DEC";
constexpr size_t kTjpgdWorkbufSize = 4096;

struct JpegMemCtx {
    const uint8_t* src = nullptr;
    size_t len = 0;
    size_t pos = 0;
    uint16_t* dst_rgb565 = nullptr;
    uint32_t src_w = 0;
    uint32_t src_h = 0;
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
    BlitTjpgdBgr888RectScaledToRgb565(static_cast<const uint8_t*>(bitmap), rect->left, rect->top,
                                      rect->right, rect->bottom, ctx->src_w, ctx->src_h,
                                      ctx->dst_rgb565, ctx->dst_w, ctx->dst_h);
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

uint8_t* AllocPsramRgb565A8(uint32_t w, uint32_t h, uint32_t* out_bytes) {
    const uint32_t bytes = w * h * 3U;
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

    // LVGL's patched lodepng writes tightly packed 4*w RGBA bytes/row (ignoring any >4 stride align).
    ConvertRgba8888ToRgb565OnBlack(decoded->data, w, h, w * 4U,
                                   reinterpret_cast<uint16_t*>(rgb565_raw));

    lv_draw_buf_destroy(decoded);
    out->rgb565_buf = rgb565_raw;
    out->width = w;
    out->height = h;
    out->byte_size = byte_size;
    return true;
}

bool DecodePngToRgb565A8(const uint8_t* data, size_t len, uint32_t max_w, uint32_t max_h,
                         DecodedRgb565A8Image* out, std::string* err_out) {
    const ValidatedImage meta = ValidateDisplayImage(data, len, max_w, max_h);
    if (!meta.ok || meta.format != ImageFormat::kPng) {
        if (err_out) *err_out = meta.error ? meta.error : "invalid PNG";
        return false;
    }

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
    if (w == 0 || h == 0 || w > max_w || h > max_h || w != meta.width || h != meta.height) {
        lv_draw_buf_destroy(decoded);
        if (err_out) *err_out = "decoded PNG dimensions mismatch";
        return false;
    }

    uint32_t byte_size = 0;
    uint8_t* rgb565a8_raw = AllocPsramRgb565A8(w, h, &byte_size);
    if (rgb565a8_raw == nullptr) {
        lv_draw_buf_destroy(decoded);
        if (err_out) *err_out = "PSRAM alloc failed for decoded PNG A8";
        return false;
    }

    ConvertRgba8888ToRgb565A8(decoded->data, w, h, w * 4U, rgb565a8_raw);
    lv_draw_buf_destroy(decoded);

    out->rgb565a8_buf = rgb565a8_raw;
    out->width = w;
    out->height = h;
    out->stride = w * 2U;
    out->byte_size = byte_size;
    return true;
}

bool DecodeJpegToRgb565(const uint8_t* data, size_t len, const ValidatedImage& meta,
                        uint32_t max_w, uint32_t max_h, uint32_t fit_out_w, uint32_t fit_out_h,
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
        jd.width > max_w || jd.height > max_h ||
        jd.width != meta.width || jd.height != meta.height) {
        heap_caps_free(workbuf);
        if (err_out) *err_out = "decoded JPEG dimensions mismatch";
        return false;
    }

    uint32_t out_w = 0;
    uint32_t out_h = 0;
    ComputeContainTargetSize(jd.width, jd.height, fit_out_w, fit_out_h, &out_w, &out_h);
    if (out_w == 0 || out_h == 0) {
        heap_caps_free(workbuf);
        if (err_out) *err_out = "invalid JPEG target dimensions";
        return false;
    }

    uint32_t byte_size = 0;
    uint8_t* rgb565_raw = AllocPsramRgb565(out_w, out_h, &byte_size);
    if (rgb565_raw == nullptr) {
        heap_caps_free(workbuf);
        if (err_out) *err_out = "PSRAM alloc failed for decoded JPEG";
        return false;
    }

    ctx.dst_rgb565 = reinterpret_cast<uint16_t*>(rgb565_raw);
    ctx.src_w = jd.width;
    ctx.src_h = jd.height;
    ctx.dst_w = out_w;
    ctx.dst_h = out_h;

    rc = jd_decomp(&jd, JpegRgb565Output, 0);
    heap_caps_free(workbuf);
    if (rc != JDR_OK) {
        heap_caps_free(rgb565_raw);
        if (err_out) *err_out = "tjpgd jd_decomp failed";
        return false;
    }

    out->rgb565_buf = rgb565_raw;
    out->width = out_w;
    out->height = out_h;
    out->byte_size = byte_size;
    return true;
}

}  // namespace

bool DecodeJpegToRgb565Unlocked(const uint8_t* data, size_t len, const ValidatedImage& meta,
                                DecodedRgb565Image* out, const char** err_out,
                                uint32_t max_w, uint32_t max_h,
                                uint32_t fit_out_w, uint32_t fit_out_h) {
    if (out == nullptr || data == nullptr || !meta.ok || meta.format != ImageFormat::kJpegBaseline) {
        if (err_out) *err_out = "invalid JPEG decode arguments";
        return false;
    }
    *out = DecodedRgb565Image{};
    return DecodeJpegToRgb565(data, len, meta, max_w, max_h, fit_out_w, fit_out_h, out, err_out);
}

bool DecodePngToRgb565Locked(const uint8_t* data, size_t len, const ValidatedImage& meta,
                             DecodedRgb565Image* out, const char** err_out) {
    if (out == nullptr || data == nullptr || !meta.ok || meta.format != ImageFormat::kPng) {
        if (err_out) *err_out = "invalid PNG decode arguments";
        return false;
    }
    *out = DecodedRgb565Image{};
    return DecodePngToRgb565(data, len, meta, out, err_out);
}

bool DecodePngToRgb565A8Locked(const uint8_t* data, size_t len, DecodedRgb565A8Image* out,
                               std::string* err_out, uint32_t max_w, uint32_t max_h) {
    if (out == nullptr || data == nullptr) {
        if (err_out) *err_out = "invalid PNG A8 decode arguments";
        return false;
    }
    *out = DecodedRgb565A8Image{};
    return DecodePngToRgb565A8(data, len, max_w, max_h, out, err_out);
}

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
        return DecodeJpegToRgb565(data, len, meta, kDisplayImageMaxWidth, kDisplayImageMaxHeight,
                                  kDisplayImageMaxWidth, kDisplayImageMaxHeight, out, err_out);
    }
    if (err_out) *err_out = "unsupported format";
    return false;
}

}  // namespace hm
