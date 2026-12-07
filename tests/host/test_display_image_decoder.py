#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Host C++ unit tests for DisplayImage RGB565 pixel conversion, contain scaling,
and (when LVGL managed_components is present) real LVGL 9.5 tjpgd Baseline JPEG decoding."""

import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TJPGD_DIR = ROOT / "managed_components" / "lvgl__lvgl" / "src" / "libs" / "tjpgd"
TJPGD_C = TJPGD_DIR / "tjpgd.c"


def make_png_rgb(width: int, height: int, r: int, g: int, b: int) -> bytes:
    """Create a valid 8-bit RGB PNG filled with solid (r, g, b)."""
    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    row = b"\x00" + bytes([r, g, b]) * width
    raw = row * height
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(raw, 6))
        + chunk(b"IEND", b"")
    )


def make_baseline_jpeg(tmpdir: Path, name: str, w: int, h: int, r: int, g: int, b: int) -> Path | None:
    """Generate a real Baseline JPEG using Pillow or macOS sips."""
    png_path = tmpdir / f"{name}.png"
    jpg_path = tmpdir / f"{name}.jpg"
    png_path.write_bytes(make_png_rgb(w, h, r, g, b))
    try:
        from PIL import Image  # type: ignore
        with Image.open(png_path) as im:
            im.convert("RGB").save(jpg_path, format="JPEG", quality=98, progressive=False, subsampling=0)
        return jpg_path
    except Exception:
        pass
    if shutil.which("sips"):
        rc = subprocess.run(
            ["sips", "-s", "format", "jpeg", "-s", "formatOptions", "98", str(png_path), "--out", str(jpg_path)],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        if rc.returncode == 0 and jpg_path.exists():
            return jpg_path
    return None


HARNESS_CPP = r"""
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "display_image_rgb565.h"
#include "protocol/image_validator.h"

#ifdef HM_TEST_WITH_TJPGD
extern "C" {
#include "tjpgd.h"
}

namespace {
struct JpegCtx {
    const uint8_t* src = nullptr;
    size_t len = 0;
    size_t pos = 0;
    uint16_t* dst = nullptr;
    uint32_t w = 0;
    uint32_t h = 0;
};

size_t MemIn(JDEC* jd, uint8_t* buff, size_t ndata) {
    auto* ctx = static_cast<JpegCtx*>(jd->device);
    if (!ctx || ctx->pos >= ctx->len) return 0;
    const size_t n = std::min(ndata, ctx->len - ctx->pos);
    if (buff && n > 0) std::memcpy(buff, ctx->src + ctx->pos, n);
    ctx->pos += n;
    return n;
}

int MemOutScaled(JDEC* jd, void* bitmap, JRECT* rect) {
    auto* ctx = static_cast<JpegCtx*>(jd->device);
    if (!ctx || !ctx->dst || !bitmap || !rect) return 0;
    hm::BlitTjpgdBgr888RectScaledToRgb565(
        static_cast<const uint8_t*>(bitmap), rect->left, rect->top, rect->right, rect->bottom,
        jd->width, jd->height, ctx->dst, ctx->w, ctx->h);
    return 1;
}

bool DecodeJpeg(const std::vector<uint8_t>& bytes, uint32_t* out_w, uint32_t* out_h,
                std::vector<uint16_t>* out_rgb565,
                uint32_t max_w = hm::kDisplayImageMaxWidth,
                uint32_t max_h = hm::kDisplayImageMaxHeight) {
    const hm::ValidatedImage meta = hm::ValidateDisplayImage(bytes.data(), bytes.size(), max_w, max_h);
    if (!meta.ok || meta.format != hm::ImageFormat::kJpegBaseline) return false;
    std::vector<uint8_t> workbuf(4096);
    JpegCtx ctx{bytes.data(), bytes.size(), 0, nullptr, 0, 0};
    JDEC jd = {};
    if (jd_prepare(&jd, MemIn, workbuf.data(), workbuf.size(), &ctx) != JDR_OK) return false;
    if (jd.width != meta.width || jd.height != meta.height) return false;
    uint32_t dst_w = 0, dst_h = 0;
    hm::ComputeContainTargetSize(jd.width, jd.height, hm::kDisplayImageMaxWidth,
                                 hm::kDisplayImageMaxHeight, &dst_w, &dst_h);
    if (dst_w == 0 || dst_h == 0) return false;
    out_rgb565->assign(static_cast<size_t>(dst_w) * dst_h, 0);
    ctx.dst = out_rgb565->data();
    ctx.w = dst_w;
    ctx.h = dst_h;
    if (jd_decomp(&jd, MemOutScaled, 0) != JDR_OK) return false;
    *out_w = dst_w;
    *out_h = dst_h;
    return true;
}

std::vector<uint8_t> ReadFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    assert(f.good());
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)),
                                std::istreambuf_iterator<char>());
}

void AssertRgb565Near(uint16_t px, uint8_t er, uint8_t eg, uint8_t eb, int tol) {
    const int r = ((px >> 11) & 0x1F) * 255 / 31;
    const int g = ((px >> 5) & 0x3F) * 255 / 63;
    const int b = (px & 0x1F) * 255 / 31;
    assert(std::abs(r - static_cast<int>(er)) <= tol);
    assert(std::abs(g - static_cast<int>(eg)) <= tol);
    assert(std::abs(b - static_cast<int>(eb)) <= tol);
}
}  // namespace
#endif

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    // 1. Exact RGB565 bit packing & Bayer dither endpoint/grid preservation
    assert(hm::PackRgb565(255, 0, 0) == 0xF800U);
    assert(hm::PackRgb565(0, 255, 0) == 0x07E0U);
    assert(hm::PackRgb565(0, 0, 255) == 0x001FU);
    assert(hm::PackRgb565(255, 255, 255) == 0xFFFFU);
    assert(hm::PackRgb565(0, 0, 0) == 0x0000U);
    for (uint32_t y = 0; y < 4; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
            assert(hm::PackRgb565Dithered(0, 0, 0, x, y) == 0x0000U);
            assert(hm::PackRgb565Dithered(255, 255, 255, x, y) == 0xFFFFU);
            assert(hm::PackRgb565Dithered(128, 64, 32, x, y) == hm::PackRgb565(128, 64, 32));
        }
    }
    // Mid-step gradient value (R=132 = 16*8 + 4) produces both 16 and 17 across the 4x4 Bayer tile
    {
        bool saw_lo = false, saw_hi = false;
        for (uint32_t y = 0; y < 4; ++y) {
            for (uint32_t x = 0; x < 4; ++x) {
                const uint16_t r5 = (hm::PackRgb565Dithered(132, 0, 0, x, y) >> 11) & 0x1FU;
                if (r5 == 16U) saw_lo = true;
                if (r5 == 17U) saw_hi = true;
            }
        }
        assert(saw_lo && saw_hi);
    }

    // 2. RGBA8888 -> RGB565 alpha compositing on black backdrop (including odd width)
    {
        const uint8_t rgba[3 * 4] = {
            255, 0,   0,   255,  // opaque red -> 0xF800
            0,   255, 0,   0,    // fully transparent green -> 0x0000 (black)
            0,   0,   255, 128,  // ~50% blue -> ~128 -> B5=16 -> 0x0010
        };
        uint16_t out[3] = {};
        hm::ConvertRgba8888ToRgb565OnBlack(rgba, 3, 1, 12, out);
        assert(out[0] == 0xF800U);
        assert(out[1] == 0x0000U);
        assert(out[2] == hm::PackRgb565(0, 0, static_cast<uint8_t>((255U * 128U) / 255U)));
    }

    // 3. BGR888 tjpgd tile blit & right/bottom edge clipping
    {
        // 2x2 BGR888 tile where bottom-right pixel exceeds a 1x1 destination
        const uint8_t bgr[4 * 3] = {
            0, 0, 255,    // (0,0) B=0, G=0, R=255 -> Red 0xF800
            255, 0, 0,    // (1,0) clipped
            0, 255, 0,    // (0,1) clipped
            255, 255, 255 // (1,1) clipped
        };
        uint16_t dst[1] = {0x1234};
        hm::BlitTjpgdBgr888RectToRgb565(bgr, 0, 0, 1, 1, dst, 1, 1);
        assert(dst[0] == 0xF800U);
    }

    // 4. Bounded contain scaling & RGB565A8 planar conversion
    assert(hm::ComputeContainImageScale(480, 320, 480, 320) == 256U);
    assert(hm::ComputeContainImageScale(480, 320, 240, 160) == 512U);
    assert(hm::ComputeContainImageScale(240, 240, 480, 320) == 128U);
    assert(hm::ComputeContainImageScale(480, 320, 1, 1) == 4096U);  // clamped (never 81920!)

    {
        uint32_t tw = 0, th = 0;
        hm::ComputeContainTargetSize(640, 480, 480, 320, &tw, &th);
        assert(tw == 426 && th == 320);
        hm::ComputeContainTargetSize(1024, 512, 480, 320, &tw, &th);
        assert(tw == 480 && th == 240);
        hm::ComputeContainTargetSize(320, 240, 480, 320, &tw, &th);
        assert(tw == 320 && th == 240);
    }

    {
        // 3x2 RGBA with padded 16-byte stride -> planar RGB565A8 (12 B color + 6 B alpha)
        const uint8_t rgba_padded[2 * 16] = {
            255, 0,   0,   255,   0, 255, 0,   128,   0, 0, 255, 0,    99, 99, 99, 99,
            255, 255, 255, 200,   0, 0,   0,   1,     128, 64, 32, 64,  88, 88, 88, 88,
        };
        uint8_t out_a8[3 * 2 * 3] = {};
        hm::ConvertRgba8888ToRgb565A8(rgba_padded, 3, 2, 16, out_a8);
        const uint16_t* rgb = reinterpret_cast<const uint16_t*>(out_a8);
        const uint8_t* alpha = out_a8 + 3 * 2 * 2;
        assert(rgb[0] == 0xF800U && alpha[0] == 255U);
        assert(rgb[1] == 0x07E0U && alpha[1] == 128U);  // non-premultiplied RGB565!
        assert(rgb[2] == 0x001FU && alpha[2] == 0U);
        assert(rgb[3] == 0xFFFFU && alpha[3] == 200U);
        assert(rgb[4] == 0x0000U && alpha[4] == 1U);
        assert(rgb[5] == hm::PackRgb565(128, 64, 32) && alpha[5] == 64U);
    }

#ifdef HM_TEST_WITH_TJPGD
    if (argc >= 6) {
        // 5. Real LVGL 9.5 tjpgd Baseline JPEG decoding (verifies exact BGR->RGB565 channel order!)
        uint32_t w = 0, h = 0;
        std::vector<uint16_t> px;

        // Pure Red 17x13 (odd dimensions -> exercises MCU edge clipping)
        auto red_jpg = ReadFile(argv[1]);
        assert(DecodeJpeg(red_jpg, &w, &h, &px));
        assert(w == 17 && h == 13 && px.size() == 17 * 13);
        for (uint16_t v : px) AssertRgb565Near(v, 255, 0, 0, 18);

        // Pure Green 32x24
        auto green_jpg = ReadFile(argv[2]);
        assert(DecodeJpeg(green_jpg, &w, &h, &px));
        assert(w == 32 && h == 24);
        for (uint16_t v : px) AssertRgb565Near(v, 0, 255, 0, 18);

        // Pure Blue 480x320 (full screen max bounds)
        auto blue_jpg = ReadFile(argv[3]);
        assert(DecodeJpeg(blue_jpg, &w, &h, &px));
        assert(w == 480 && h == 320 && px.size() == 480 * 320);
        AssertRgb565Near(px.front(), 0, 0, 255, 18);
        AssertRgb565Near(px.back(), 0, 0, 255, 18);

        // Truncated / corrupt-body JPEG MUST be rejected cleanly without crash
        auto corrupt_jpg = ReadFile(argv[4]);
        assert(!DecodeJpeg(corrupt_jpg, &w, &h, &px));

        // VGA 640x480 camera shutter preview: rejected at default 480x320, downscaled to 426x320 at 2048x2048
        auto vga_jpg = ReadFile(argv[5]);
        assert(!DecodeJpeg(vga_jpg, &w, &h, &px));
        assert(DecodeJpeg(vga_jpg, &w, &h, &px, 2048, 2048));
        assert(w == 426 && h == 320 && px.size() == 426 * 320);
        AssertRgb565Near(px.front(), 0, 200, 120, 20);
        AssertRgb565Near(px[px.size() / 2], 0, 200, 120, 20);
        AssertRgb565Near(px.back(), 0, 200, 120, 20);

        std::cout << "test_display_image_decoder (with real LVGL tjpgd): ALL PASSED\n";
        return 0;
    }
#endif

    std::cout << "test_display_image_decoder: ALL PASSED\n";
    return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        src = tmp / "harness.cc"
        exe = tmp / "harness"
        src.write_text(HARNESS_CPP, encoding="utf-8")

        args: list[str] = []
        use_tjpgd = TJPGD_C.exists()
        cmd = [
            "c++",
            "-std=c++17",
            "-Wall",
            "-Wextra",
            "-Werror",
            f"-I{ROOT / 'main'}",
            f"-I{ROOT / 'optional_components' / 'hm_lvgl_ui' / 'include'}",
        ]

        if use_tjpgd:
            # Compile LVGL 9.5's exact tjpgd.c as C alongside our C++ harness.
            tjpgd_obj = tmp / "tjpgd.o"
            c_cmd = [
                "cc",
                "-O2",
                "-DLV_CONF_SKIP",
                "-DLV_USE_TJPGD=1",
                f"-I{TJPGD_DIR}",
                "-c",
                str(TJPGD_C),
                "-o",
                str(tjpgd_obj),
            ]
            subprocess.run(c_cmd, check=True)
            cmd.extend([
                "-DHM_TEST_WITH_TJPGD",
                "-DLV_CONF_SKIP",
                "-DLV_USE_TJPGD=1",
                f"-I{TJPGD_DIR}",
                str(src),
                str(tjpgd_obj),
                "-o",
                str(exe),
            ])
            red = make_baseline_jpeg(tmp, "red_17x13", 17, 13, 255, 0, 0)
            green = make_baseline_jpeg(tmp, "green_32x24", 32, 24, 0, 255, 0)
            blue = make_baseline_jpeg(tmp, "blue_480x320", 480, 320, 0, 0, 255)
            vga = make_baseline_jpeg(tmp, "vga_640x480", 640, 480, 0, 200, 120)
            if red and green and blue and vga:
                corrupt = tmp / "corrupt.jpg"
                raw = bytearray(red.read_bytes())
                # Keep valid SOI + headers + SOS, truncate scan stream mid-MCU.
                corrupt.write_bytes(bytes(raw[: max(24, len(raw) - 25)]))
                args = [str(red), str(green), str(blue), str(corrupt), str(vga)]
        else:
            cmd.extend([str(src), "-o", str(exe)])

        subprocess.run(cmd, check=True)
        subprocess.run([str(exe), *args], check=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
