#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Deterministic 8x supersampled vector icon generator & verifier for Home Mate 3.5" UI.

Outputs crisp anti-aliased RGBA PNG icons under optional_components/hm_lvgl_ui/assets/icons/
so the embedded LVGL UI uses zero emoji and maintains a unified 2px-stroke visual language.

Usage:
  python3 tools/gen_ui_icons.py
  python3 tools/gen_ui_icons.py --verify
"""

from __future__ import annotations

import argparse
import math
from pathlib import Path
import sys
from typing import Callable

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
ICONS_DIR = ROOT / "optional_components" / "hm_lvgl_ui" / "assets" / "icons"
SS = 8  # 8x supersampling for crisp anti-aliased vector edges
MAX_TOTAL_BYTES = 16 * 1024


def _rgba(hex_rgb: int, alpha: int = 255) -> tuple[int, int, int, int]:
    return ((hex_rgb >> 16) & 0xFF, (hex_rgb >> 8) & 0xFF, hex_rgb & 0xFF, alpha)


def _line_round(
    draw: ImageDraw.ImageDraw,
    p0: tuple[float, float],
    p1: tuple[float, float],
    color: tuple[int, int, int, int],
    width: float,
) -> None:
    x0, y0 = p0
    x1, y1 = p1
    w = max(1, int(round(width)))
    draw.line([(x0, y0), (x1, y1)], fill=color, width=w)
    r = width * 0.5
    draw.ellipse([x0 - r, y0 - r, x0 + r, y0 + r], fill=color)
    draw.ellipse([x1 - r, y1 - r, x1 + r, y1 + r], fill=color)


def _arc_stroke(
    draw: ImageDraw.ImageDraw,
    cx: float,
    cy: float,
    radius: float,
    deg_start: float,
    deg_end: float,
    color: tuple[int, int, int, int],
    width: float,
    steps: int = 48,
) -> None:
    pts = []
    for i in range(steps + 1):
        ang = math.radians(deg_start + (deg_end - deg_start) * i / steps)
        pts.append((cx + math.cos(ang) * radius, cy + math.sin(ang) * radius))
    for a, b in zip(pts, pts[1:]):
        _line_round(draw, a, b, color, width)


def _draw_mic(color_hex: int, slashed: bool) -> Image.Image:
    size = 22
    s = size * SS
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    col = _rgba(color_hex)
    sc = s / 24.0
    sw = 2.15 * sc

    # Capsule body (rounded rect: x=9..15, y=2.5..13)
    d.rounded_rectangle(
        [9.0 * sc, 2.5 * sc, 15.0 * sc, 13.0 * sc],
        radius=3.0 * sc,
        outline=col,
        width=int(round(sw)),
    )
    # U-cradle arc around bottom of capsule
    _arc_stroke(d, 12.0 * sc, 10.5 * sc, 6.2 * sc, 0, 180, col, sw)
    # Vertical stem + small base
    _line_round(d, (12.0 * sc, 16.7 * sc), (12.0 * sc, 21.0 * sc), col, sw)
    _line_round(d, (8.8 * sc, 21.0 * sc), (15.2 * sc, 21.0 * sc), col, sw)

    if slashed:
        # Clear a tiny dark gap under the slash so the cut reads crisply
        _line_round(d, (3.2 * sc, 3.2 * sc), (20.8 * sc, 20.8 * sc), (0, 0, 0, 0), sw * 1.9)
        _line_round(d, (3.2 * sc, 3.2 * sc), (20.8 * sc, 20.8 * sc), col, sw)

    return im.resize((size, size), Image.Resampling.LANCZOS)


def _draw_wave() -> Image.Image:
    size = 16
    s = size * SS
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    col = _rgba(0xFCD34D)
    sc = s / 24.0
    sw = 2.2 * sc
    bars = [(4.0, 9.5, 14.5), (8.0, 6.5, 17.5), (12.0, 3.5, 20.5), (16.0, 7.0, 17.0), (20.0, 10.0, 14.0)]
    for x, y0, y1 in bars:
        _line_round(d, (x * sc, y0 * sc), (x * sc, y1 * sc), col, sw)
    return im.resize((size, size), Image.Resampling.LANCZOS)


def _draw_music() -> Image.Image:
    size = 18
    s = size * SS
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    col = _rgba(0xC084FC)
    sc = s / 24.0
    sw = 2.1 * sc
    _line_round(d, (9.0 * sc, 17.5 * sc), (9.0 * sc, 5.2 * sc), col, sw)
    _line_round(d, (20.0 * sc, 15.5 * sc), (20.0 * sc, 3.5 * sc), col, sw)
    _line_round(d, (9.0 * sc, 5.2 * sc), (20.0 * sc, 3.5 * sc), col, sw * 1.15)
    for cx, cy in [(6.5, 17.8), (17.5, 15.8)]:
        r = 2.8 * sc
        d.ellipse([(cx * sc - r), (cy * sc - r), (cx * sc + r), (cy * sc + r)], fill=col)
    return im.resize((size, size), Image.Resampling.LANCZOS)


def _draw_heart() -> Image.Image:
    size = 24
    s = size * SS
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    col = _rgba(0xFB7185)
    hi = _rgba(0xFFE4E6, 170)
    sc = s / 24.0
    pts = []
    for i in range(180):
        t = (2.0 * math.pi * i) / 180.0
        x = 16.0 * (math.sin(t) ** 3)
        y = -(13.0 * math.cos(t) - 5.0 * math.cos(2 * t) - 2.0 * math.cos(3 * t) - math.cos(4 * t))
        pts.append(((12.0 + x * 0.56) * sc, (11.6 + y * 0.56) * sc))
    d.polygon(pts, fill=col)
    d.ellipse([6.2 * sc, 6.2 * sc, 9.2 * sc, 9.2 * sc], fill=hi)
    return im.resize((size, size), Image.Resampling.LANCZOS)


def _draw_sparkle() -> Image.Image:
    size = 24
    s = size * SS
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    col = _rgba(0xFDE047)
    sc = s / 24.0
    pts = []
    for i in range(160):
        t = (2.0 * math.pi * i) / 160.0
        # Astroid-like soft 4-point star
        ca, sa = math.cos(t), math.sin(t)
        r = 9.8 * (0.28 + 0.72 * (max(abs(ca), abs(sa)) ** 5))
        pts.append(((12.0 + ca * r) * sc, (12.0 + sa * r) * sc))
    d.polygon(pts, fill=col)
    d.ellipse([10.0 * sc, 10.0 * sc, 14.0 * sc, 14.0 * sc], fill=_rgba(0xFEF9C3))
    return im.resize((size, size), Image.Resampling.LANCZOS)


def _draw_diag() -> Image.Image:
    # Clean 3-horizontal-slider tuning icon (replaces clunky gear glyph)
    size = 18
    s = size * SS
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    col = _rgba(0xE2E8F0)
    accent = _rgba(0x38BDF8)
    sc = s / 24.0
    sw = 2.0 * sc
    rows = [(6.0, 9.0), (12.0, 15.5), (18.0, 10.5)]
    for y, kx in rows:
        _line_round(d, (3.2 * sc, y * sc), (20.8 * sc, y * sc), col, sw * 0.85)
        r = 2.6 * sc
        d.ellipse([kx * sc - r, y * sc - r, kx * sc + r, y * sc + r], fill=accent, outline=col, width=int(round(1.0 * sc)))
    return im.resize((size, size), Image.Resampling.LANCZOS)


def _draw_wx_sun() -> Image.Image:
    size = 20
    s = size * SS
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    col = _rgba(0xFCD34D)
    sc = s / 24.0
    sw = 2.1 * sc
    r = 4.4 * sc
    d.ellipse([12.0 * sc - r, 12.0 * sc - r, 12.0 * sc + r, 12.0 * sc + r], outline=col, width=int(round(sw)))
    for i in range(8):
        ang = math.radians(i * 45.0)
        p0 = ((12.0 + math.cos(ang) * 7.4) * sc, (12.0 + math.sin(ang) * 7.4) * sc)
        p1 = ((12.0 + math.cos(ang) * 9.8) * sc, (12.0 + math.sin(ang) * 9.8) * sc)
        _line_round(d, p0, p1, col, sw)
    return im.resize((size, size), Image.Resampling.LANCZOS)


def _draw_cloud_shape(
    d: ImageDraw.ImageDraw, sc: float, sw: float, col: tuple[int, int, int, int], y_shift: float = 0.0
) -> None:
    # Draw crisp rounded cloud silhouette by drawing thick filled union then punching interior
    circles = [
        (8.6, 13.6 + y_shift, 4.4),
        (13.6, 10.8 + y_shift, 5.2),
        (17.4, 14.0 + y_shift, 3.8),
    ]
    # Outer stroke
    for cx, cy, r in circles:
        d.ellipse([(cx - r) * sc, (cy - r) * sc, (cx + r) * sc, (cy + r) * sc], fill=col)
    d.rectangle([8.6 * sc, (12.0 + y_shift) * sc, 17.4 * sc, (17.9 + y_shift) * sc], fill=col)
    # Inner cutout to produce clean uniform outline
    inset = sw / sc
    for cx, cy, r in circles:
        ri = max(0.5, r - inset)
        d.ellipse([(cx - ri) * sc, (cy - ri) * sc, (cx + ri) * sc, (cy + ri) * sc], fill=(0, 0, 0, 0))
    d.rectangle(
        [8.6 * sc, (12.0 + y_shift) * sc, 17.4 * sc, (17.9 + y_shift - inset) * sc],
        fill=(0, 0, 0, 0),
    )


def _draw_wx_cloud() -> Image.Image:
    size = 20
    s = size * SS
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    sc = s / 24.0
    _draw_cloud_shape(d, sc, 2.1 * sc, _rgba(0xE2E8F0), y_shift=0.8)
    return im.resize((size, size), Image.Resampling.LANCZOS)


def _draw_wx_rain() -> Image.Image:
    size = 20
    s = size * SS
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    sc = s / 24.0
    sw = 2.0 * sc
    _draw_cloud_shape(d, sc, sw, _rgba(0xCBD5E1), y_shift=-2.0)
    rain_col = _rgba(0x38BDF8)
    _line_round(d, (8.8 * sc, 18.0 * sc), (7.5 * sc, 21.3 * sc), rain_col, sw)
    _line_round(d, (13.2 * sc, 18.0 * sc), (11.9 * sc, 21.3 * sc), rain_col, sw)
    _line_round(d, (17.5 * sc, 18.0 * sc), (16.2 * sc, 21.3 * sc), rain_col, sw)
    return im.resize((size, size), Image.Resampling.LANCZOS)


def _draw_wx_snow() -> Image.Image:
    size = 20
    s = size * SS
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    col = _rgba(0xBAE6FD)
    sc = s / 24.0
    sw = 2.0 * sc
    for i in range(3):
        ang = math.radians(i * 60.0)
        dx, dy = math.cos(ang) * 8.6, math.sin(ang) * 8.6
        _line_round(d, ((12.0 - dx) * sc, (12.0 - dy) * sc), ((12.0 + dx) * sc, (12.0 + dy) * sc), col, sw)
    d.ellipse([9.6 * sc, 9.6 * sc, 14.4 * sc, 14.4 * sc], fill=col)
    return im.resize((size, size), Image.Resampling.LANCZOS)


ICON_SPECS: dict[str, tuple[int, int, Callable[[], Image.Image]]] = {
    "ic_mic_on.png": (22, 22, lambda: _draw_mic(0x34D399, False)),
    "ic_mic_off.png": (22, 22, lambda: _draw_mic(0xFB7185, True)),
    "ic_mic_on_cyan.png": (22, 22, lambda: _draw_mic(0x38BDF8, False)),
    "ic_mic_on_ink.png": (22, 22, lambda: _draw_mic(0x202B2D, False)),
    "ic_wave.png": (16, 16, _draw_wave),
    "ic_music.png": (18, 18, _draw_music),
    "ic_heart.png": (24, 24, _draw_heart),
    "ic_sparkle.png": (24, 24, _draw_sparkle),
    "ic_diag.png": (18, 18, _draw_diag),
    "ic_wx_sun.png": (20, 20, _draw_wx_sun),
    "ic_wx_cloud.png": (20, 20, _draw_wx_cloud),
    "ic_wx_rain.png": (20, 20, _draw_wx_rain),
    "ic_wx_snow.png": (20, 20, _draw_wx_snow),
}


def generate_all() -> None:
    ICONS_DIR.mkdir(parents=True, exist_ok=True)
    for name, (_, _, fn) in ICON_SPECS.items():
        img = fn()
        img.save(ICONS_DIR / name, format="PNG", optimize=True)


def verify_all() -> int:
    errors: list[str] = []
    total = 0
    for name, (w, h, _) in ICON_SPECS.items():
        p = ICONS_DIR / name
        if not p.is_file():
            errors.append(f"Missing icon: {p}")
            continue
        total += p.stat().st_size
        with Image.open(p) as im:
            if im.format != "PNG" or im.mode != "RGBA" or im.size != (w, h):
                errors.append(f"{name}: expected PNG RGBA {w}x{h}, got {im.format} {im.mode} {im.size}")
    if total > MAX_TOTAL_BYTES:
        errors.append(f"Total icon size {total} B exceeds budget {MAX_TOTAL_BYTES} B")
    if errors:
        print("UI ICON VERIFY FAILED:", file=sys.stderr)
        for e in errors:
            print("  - " + e, file=sys.stderr)
        return 1
    print(f"UI ICON VERIFY PASSED: {len(ICON_SPECS)} icons, total={total} B ({total/1024:.1f} KB)")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--verify", action="store_true")
    args = ap.parse_args()
    if not args.verify:
        generate_all()
    return verify_all()


if __name__ == "__main__":
    raise SystemExit(main())
