#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Deterministic commercial-master XiaoRui-chan asset pipeline & verifier.

Inputs (commercial master artworks under tools/assets_raw/):
  - raw_s1_bg_galgame.jpg   (Screen 1 warm window backdrop)
  - raw_s2_bg_pop.jpg       (Screen 2 ZZZ/P5 dark charcoal cyan/yellow backdrop)
  - raw_s1_4poses_sheet.jpg (Screen 1 Galgame 2x2 green-screen poses)
  - raw_s2_4poses_sheet.jpg (Screen 2 chibi sticker 2x2 green-screen poses)

Outputs:
  - optional_components/hm_lvgl_ui/assets/ui/  (22 runtime assets <= 750 KB)
  - optional_components/hm_lvgl_ui/include/xiaorui_asset_anchors.h
  - docs/assets_preview/{s1_poses_preview,s2_poses_preview,diffs_preview}.png

Usage:
  python3 tools/gen_xiaorui_assets.py
  python3 tools/gen_xiaorui_assets.py --verify
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import math
from pathlib import Path
import struct
import sys

import cv2
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parent.parent
RAW_ASSETS_DIR = ROOT / "tools" / "assets_raw"
UI_ASSETS_DIR = ROOT / "optional_components" / "hm_lvgl_ui" / "assets" / "ui"
ANCHORS_HEADER = ROOT / "optional_components" / "hm_lvgl_ui" / "include" / "xiaorui_asset_anchors.h"
PREVIEW_DIR = ROOT / "docs" / "assets_preview"

RAW_S1_BG = RAW_ASSETS_DIR / "raw_s1_bg_galgame.jpg"
RAW_S2_BG = RAW_ASSETS_DIR / "raw_s2_bg_pop.jpg"
RAW_S1_SHEET = RAW_ASSETS_DIR / "raw_s1_4poses_sheet.jpg"
RAW_S2_SHEET = RAW_ASSETS_DIR / "raw_s2_4poses_sheet.jpg"

MAX_TOTAL_BYTES = 750 * 1024  # 768,000 bytes strict budget
MAX_ASSET_NAME_LEN = 30       # AssetsPartition::MmapAssetsTable.asset_name[32]

S1_BG_SIZE = (480, 320)
S2_BG_SIZE = (480, 320)

S1_SIZE = (220, 276)
S1_DIFF_SIZE = (74, 52)

S2_SIZE = (210, 250)
S2_DIFF_SIZE = (70, 50)

S5_ICON_SIZE = (44, 44)

EXPECTED_SPECS: dict[str, tuple[int, int, str]] = {
    "s1_bg.jpg": (480, 320, "JPEG"),
    "s2_bg.jpg": (480, 320, "JPEG"),
    "s1_pose_idle.png": (220, 276, "PNG"),
    "s1_pose_speak.png": (220, 276, "PNG"),
    "s1_pose_music_think.png": (220, 276, "PNG"),
    "s1_pose_sleep.png": (220, 276, "PNG"),
    "s1_diff_blink.png": (74, 52, "PNG"),
    "s1_diff_listen.png": (74, 52, "PNG"),
    "s1_diff_mouth_mid.png": (74, 52, "PNG"),
    "s1_diff_mouth_wide.png": (74, 52, "PNG"),
    "s1_diff_blush.png": (74, 52, "PNG"),
    "s1_diff_dizzy.png": (74, 52, "PNG"),
    "s1_diff_wink.png": (74, 52, "PNG"),
    "s2_pose_idle.png": (210, 250, "PNG"),
    "s2_pose_speak.png": (210, 250, "PNG"),
    "s2_pose_music_think.png": (210, 250, "PNG"),
    "s2_pose_sleep.png": (210, 250, "PNG"),
    "s2_diff_blink.png": (70, 50, "PNG"),
    "s2_diff_mouth_mid.png": (70, 50, "PNG"),
    "s2_diff_mouth_wide.png": (70, 50, "PNG"),
    "s2_diff_wink.png": (70, 50, "PNG"),
    "s5_game_icon.png": (44, 44, "PNG"),
}


@dataclass
class SheetAlignment:
    poses_rgba_raw: dict[str, np.ndarray]
    shifts: dict[str, tuple[int, int]]
    union_bbox: tuple[int, int, int, int]
    scale: float
    canvas_offset: tuple[float, float]
    idle_face_box_raw: tuple[int, int, int, int]
    diff_offset: tuple[int, int]
    poses_1x: dict[str, Image.Image]


# ---------------------------------------------------------------------------
# Step A: Backdrops (Baseline SOF0 JPEG, Lanczos 480x320)
# ---------------------------------------------------------------------------
def build_backdrop_jpeg(src_path: Path, dst_path: Path, size: tuple[int, int], quality: int = 84) -> None:
    if not src_path.is_file():
        raise FileNotFoundError(f"Missing raw backdrop artwork: {src_path}")
    im = Image.open(src_path).convert("RGB")
    sw, sh = im.size
    tw, th = size
    target_ar = tw / th
    src_ar = sw / sh
    if abs(src_ar - target_ar) > 1e-3:
        if src_ar > target_ar:
            new_w = int(round(sh * target_ar))
            x0 = (sw - new_w) // 2
            im = im.crop((x0, 0, x0 + new_w, sh))
        else:
            new_h = int(round(sw / target_ar))
            y0 = (sh - new_h) // 2
            im = im.crop((0, y0, sw, y0 + new_h))
    resized = im.resize(size, Image.Resampling.LANCZOS)
    resized = resized.filter(ImageFilter.UnsharpMask(radius=0.8, percent=45, threshold=2))
    resized.save(
        dst_path,
        format="JPEG",
        quality=quality,
        optimize=True,
        progressive=False,
        subsampling=0,
    )


# ---------------------------------------------------------------------------
# Step B: Quadrant Slicing + Chroma-Key + Color Unmix + Green De-spill
# ---------------------------------------------------------------------------
def split_quadrants_by_valley(sheet_path: Path) -> dict[str, np.ndarray]:
    if not sheet_path.is_file():
        raise FileNotFoundError(f"Missing raw 2x2 pose sheet: {sheet_path}")
    arr = np.array(Image.open(sheet_path).convert("RGB"))
    h, w = arr.shape[:2]
    r = arr[:, :, 0].astype(np.int16)
    g = arr[:, :, 1].astype(np.int16)
    b = arr[:, :, 2].astype(np.int16)
    ex = g - np.maximum(r, b)

    x_mid = w // 2
    y_mid = h // 2
    sx = (x_mid - 32) + int(np.argmax(ex[:, x_mid - 32 : x_mid + 33].min(axis=0)))
    y_l = (y_mid - 32) + int(np.argmax(ex[y_mid - 32 : y_mid + 48, :sx].min(axis=1)))
    y_r = (y_mid - 32) + int(np.argmax(ex[y_mid - 32 : y_mid + 48, sx:].min(axis=1)))

    return {
        "idle": arr[:y_l, :sx],
        "speak": arr[:y_r, sx:],
        "music_think": arr[y_l:, :sx],
        "sleep": arr[y_r:, sx:],
    }


def chroma_key_and_despill(rgb: np.ndarray, is_s2_sticker: bool = False) -> np.ndarray:
    """Connected-component green-screen matte + edge color unmixing + warm-aware despill."""
    h, w = rgb.shape[:2]
    hsv = cv2.cvtColor(rgb, cv2.COLOR_RGB2HSV)
    H = hsv[:, :, 0]
    S = hsv[:, :, 1]
    V = hsv[:, :, 2]

    rf = rgb[:, :, 0].astype(np.float32)
    gf = rgb[:, :, 1].astype(np.float32)
    bf = rgb[:, :, 2].astype(np.float32)
    ex = gf - np.maximum(rf, bf)

    # Pure green-screen seed pixels (high saturation green excess)
    seed = ((H >= 40) & (H <= 88) & (S >= 95) & (V >= 105) & (ex >= 62)).astype(np.uint8)
    n_lbl, lbls, stats, _ = cv2.connectedComponentsWithStats(seed, connectivity=8)
    clean_seed = np.zeros((h, w), dtype=np.uint8)
    for idx in range(1, n_lbl):
        area = int(stats[idx, cv2.CC_STAT_AREA])
        x0 = int(stats[idx, cv2.CC_STAT_LEFT])
        y0 = int(stats[idx, cv2.CC_STAT_TOP])
        bw = int(stats[idx, cv2.CC_STAT_WIDTH])
        bh = int(stats[idx, cv2.CC_STAT_HEIGHT])
        touches_border = (x0 == 0) or (y0 == 0) or (x0 + bw >= w) or (y0 + bh >= h)
        if touches_border or area >= 12:
            clean_seed[lbls == idx] = 1

    # Also capture enclosed green-screen pockets regardless of area (including bright white-border-mixed gaps)
    enclosed_seed = (
        (H >= 44) & (H <= 82) & (V >= 105) & (ex >= 48) & ((S >= 105) | (V >= 165))
    ) | ((H >= 40) & (H <= 88) & (S >= 95) & (V >= 105) & (ex >= 55))
    clean_seed[enclosed_seed] = 1

    # Estimate typical pure green-screen RGB from clean_seed median
    if np.any(clean_seed):
        bg_r = float(np.median(rf[clean_seed == 1]))
        bg_g = float(np.median(gf[clean_seed == 1]))
        bg_b = float(np.median(bf[clean_seed == 1]))
    else:
        bg_r, bg_g, bg_b = 8.0, 247.0, 5.0

    # Distance in pixels from pure green-screen seed
    fg_mask = (1 - clean_seed).astype(np.uint8)
    dist = cv2.distanceTransform(fg_mask, cv2.DIST_L2, 5)

    # Matte transition zone strictly within 5.0 px of green background (protects interior white/cyan!)
    ex_lo = 10.0
    ex_hi = 178.0 if is_s2_sticker else 148.0
    alpha_edge = np.clip((ex_hi - ex) / (ex_hi - ex_lo), 0.0, 1.0)
    # Gentle smoothstep for clean AA ramp
    alpha_edge = alpha_edge * alpha_edge * (3.0 - 2.0 * alpha_edge)

    alpha = np.where(dist > 4.5, 1.0, alpha_edge)
    alpha[clean_seed == 1] = 0.0
    # Ensure tiny residual fringe with very high green excess is cleared
    alpha[(dist <= 4.5) & (ex >= ex_hi)] = 0.0
    alpha[alpha < 0.04] = 0.0

    # Unmix background green color on semi-transparent edges (R & B recovery for crisp white borders & outlines)
    out_r = rf.copy()
    out_g = gf.copy()
    out_b = bf.copy()

    semi = (alpha >= 0.08) & (alpha < 0.99) & (dist <= 4.5)
    inv_a = np.where(semi, 1.0 / np.maximum(alpha, 0.08), 1.0)
    out_r = np.where(semi, np.clip((rf - (1.0 - alpha) * bg_r) * inv_a, 0.0, 255.0), out_r)
    out_b = np.where(semi, np.clip((bf - (1.0 - alpha) * bg_b) * inv_a, 0.0, 255.0), out_b)
    out_g = np.where(semi, np.clip((gf - (1.0 - alpha) * bg_g) * inv_a, 0.0, 255.0), out_g)

    # De-spill green channel across transition zone & any residual high-chroma green-cast pixels
    # (ex > 35 & S >= 95 preserves genuine low-saturation yellow-bell + cyan-collar glow on s2_pose_speak)
    despill_zone = (
        (dist <= 5.5)
        | (alpha < 1.0)
        | ((H >= 40) & (H <= 88) & (S >= 95) & (V >= 105) & (ex > 35))
    )
    warm_gold = out_r > (out_b + 18.0)
    max_rb = np.maximum(out_r, out_b)
    gold_cap = 0.94 * out_r + 0.06 * out_b
    g_cap = np.where(warm_gold, gold_cap, max_rb)
    out_g = np.where(despill_zone, np.minimum(out_g, g_cap), out_g)

    # Prune tiny isolated dust components in the raw alpha mask before downsampling
    n_fg, fg_lbls, fg_stats, _ = cv2.connectedComponentsWithStats((alpha > 0.0).astype(np.uint8), connectivity=8)
    for idx in range(1, n_fg):
        if int(fg_stats[idx, cv2.CC_STAT_AREA]) <= 6:
            alpha[fg_lbls == idx] = 0.0

    # Clean RGB in fully transparent pixels
    zero_a = alpha <= 0.0
    out_r[zero_a] = 0.0
    out_g[zero_a] = 0.0
    out_b[zero_a] = 0.0

    rgba = np.stack(
        [
            np.clip(np.round(out_r), 0, 255).astype(np.uint8),
            np.clip(np.round(out_g), 0, 255).astype(np.uint8),
            np.clip(np.round(out_b), 0, 255).astype(np.uint8),
            np.clip(np.round(alpha * 255.0), 0, 255).astype(np.uint8),
        ],
        axis=-1,
    )
    return rgba


def resize_premultiplied_rgba(rgba: np.ndarray, dst_w: int, dst_h: int, use_area: bool = False) -> Image.Image:
    """Premultiplied-alpha resize prevents dark/dirty edge fringes."""
    f = rgba.astype(np.float32)
    a = f[:, :, 3:4] / 255.0
    premult = np.concatenate([f[:, :, :3] * a, f[:, :, 3:4]], axis=-1)
    if use_area:
        res = cv2.resize(premult, (dst_w, dst_h), interpolation=cv2.INTER_AREA)
    else:
        chans = []
        for c in range(4):
            im_c = Image.fromarray(premult[:, :, c], mode="F").resize((dst_w, dst_h), Image.Resampling.LANCZOS)
            chans.append(np.array(im_c, dtype=np.float32))
        res = np.stack(chans, axis=-1)
    res_a = np.clip(res[:, :, 3], 0.0, 255.0)
    safe_a = np.where(res_a > 6.0, res_a / 255.0, 1.0)
    rgb = np.where(res_a[:, :, None] > 6.0, res[:, :, :3] / safe_a[:, :, None], 0.0)
    # Final edge green-spill guard after resampling
    warm_gold = rgb[:, :, 0] > (rgb[:, :, 2] + 18.0)
    g_cap = np.where(warm_gold, 0.94 * rgb[:, :, 0] + 0.06 * rgb[:, :, 2], np.maximum(rgb[:, :, 0], rgb[:, :, 2]))
    edge = res_a < 250.0
    rgb[:, :, 1] = np.where(edge, np.minimum(rgb[:, :, 1], g_cap), rgb[:, :, 1])
    res_a = np.where(res_a > 6.0, res_a, 0.0)

    out = np.concatenate(
        [
            np.clip(np.round(rgb), 0, 255).astype(np.uint8),
            np.clip(np.round(res_a), 0, 255).astype(np.uint8)[..., None],
        ],
        axis=-1,
    )
    return Image.fromarray(out, "RGBA")


def detect_idle_face_box(rgb: np.ndarray) -> tuple[int, int, int, int]:
    r = rgb[:, :, 0].astype(np.int16)
    g = rgb[:, :, 1].astype(np.int16)
    b = rgb[:, :, 2].astype(np.int16)
    skin = (r > 215) & (g > 170) & (g < 245) & (b > 160) & ((r - b) >= 15) & ((r - b) <= 75) & (r >= g)
    skin[295:, :] = False
    skin[:95, :] = False
    n_lbl, _, stats, _ = cv2.connectedComponentsWithStats(skin.astype(np.uint8))
    if n_lbl <= 1:
        raise RuntimeError("Failed to detect XiaoRui face skin region in idle pose")
    best = 1 + int(np.argmax(stats[1:, cv2.CC_STAT_AREA]))
    return (
        int(stats[best, cv2.CC_STAT_LEFT]),
        int(stats[best, cv2.CC_STAT_TOP]),
        int(stats[best, cv2.CC_STAT_WIDTH]),
        int(stats[best, cv2.CC_STAT_HEIGHT]),
    )


def align_and_scale_sheet(
    sheet_path: Path,
    target_size: tuple[int, int],
    diff_size: tuple[int, int],
    is_s2_sticker: bool,
    bottom_flush: bool,
) -> SheetAlignment:
    quads = split_quadrants_by_valley(sheet_path)
    poses_rgba: dict[str, np.ndarray] = {}
    for name, q_rgb in quads.items():
        poses_rgba[name] = chroma_key_and_despill(q_rgb, is_s2_sticker=is_s2_sticker)

    idle_rgb = quads["idle"]
    fx, fy, fw, fh = detect_idle_face_box(idle_rgb)

    # Masked template of face contour/cheeks/chin/forehead (excluding eye & mouth openings)
    pad = 8
    tx0, ty0, tx1, ty1 = fx - pad, fy - pad, fx + fw + pad, fy + fh + pad
    tmpl = cv2.cvtColor(idle_rgb[ty0:ty1, tx0:tx1], cv2.COLOR_RGB2GRAY)
    tmask = np.ones_like(tmpl, dtype=np.uint8) * 255
    tmask[pad + int(0.18 * fh) : pad + int(0.60 * fh), pad + int(0.10 * fw) : pad + int(0.90 * fw)] = 0
    tmask[pad + int(0.68 * fh) : pad + int(0.96 * fh), pad + int(0.25 * fw) : pad + int(0.75 * fw)] = 0

    shifts: dict[str, tuple[int, int]] = {}
    ux0, uy0, ux1, uy1 = 9999, 9999, -9999, -9999
    for pose, rgba in poses_rgba.items():
        if pose == "idle":
            dx, dy = 0, 0
        else:
            roi = cv2.cvtColor(quads[pose][:350, 80:430], cv2.COLOR_RGB2GRAY)
            res = cv2.matchTemplate(roi, tmpl, cv2.TM_CCOEFF_NORMED, mask=tmask)
            _, _, _, max_loc = cv2.minMaxLoc(res)
            mx, my = 80 + max_loc[0] + pad, max_loc[1] + pad
            dx, dy = mx - fx, my - fy
        shifts[pose] = (dx, dy)

        ys, xs = np.where(rgba[:, :, 3] > 24)
        bx0, bx1 = int(xs.min()) - dx, int(xs.max()) - dx
        by0, by1 = int(ys.min()) - dy, int(ys.max()) - dy
        ux0, uy0 = min(ux0, bx0), min(uy0, by0)
        ux1, uy1 = max(ux1, bx1), max(uy1, by1)

    uw = ux1 - ux0 + 1
    uh = uy1 - uy0 + 1
    tw, th = target_size
    scale = min((tw - 2) / uw, (th - 2) / uh)
    scaled_w = uw * scale
    scaled_h = uh * scale
    x_off = (tw - scaled_w) * 0.5
    y_off = float(th - round(scaled_h)) if bottom_flush else (th - scaled_h) * 0.5

    poses_1x: dict[str, Image.Image] = {}
    for pose, rgba in poses_rgba.items():
        dx, dy = shifts[pose]
        # Extract the union region shifted by (dx, dy) in raw coordinates
        qh, qw = rgba.shape[:2]
        src_x0 = ux0 + dx
        src_y0 = uy0 + dy
        src_x1 = ux1 + 1 + dx
        src_y1 = uy1 + 1 + dy

        union_crop = np.zeros((uh, uw, 4), dtype=np.uint8)
        cx0 = max(0, src_x0)
        cy0 = max(0, src_y0)
        cx1 = min(qw, src_x1)
        cy1 = min(qh, src_y1)
        if cx1 > cx0 and cy1 > cy0:
            union_crop[cy0 - src_y0 : cy1 - src_y0, cx0 - src_x0 : cx1 - src_x0] = rgba[cy0:cy1, cx0:cx1]

        dw_int = max(1, int(round(scaled_w)))
        dh_int = max(1, int(round(scaled_h)))
        resized = resize_premultiplied_rgba(union_crop, dw_int, dh_int)
        canvas = Image.new("RGBA", target_size, (0, 0, 0, 0))
        canvas.alpha_composite(resized, dest=(int(round(x_off)), int(round(y_off))))
        # Prune isolated tiny dust specks (area <= 3) outside the main silhouette at 1x scale
        c_arr = np.array(canvas)
        for thresh in (0, 20):
            n_c, c_lbls, c_stats, _ = cv2.connectedComponentsWithStats((c_arr[:, :, 3] > thresh).astype(np.uint8), connectivity=8)
            for idx in range(1, n_c):
                if int(c_stats[idx, cv2.CC_STAT_AREA]) <= 3:
                    mask_speck = c_lbls == idx
                    if thresh == 0 or int(c_arr[:, :, 3][mask_speck].max()) < 64:
                        c_arr[mask_speck] = 0
        c_arr[c_arr[:, :, 3] == 0, :3] = 0
        poses_1x[pose] = Image.fromarray(c_arr, "RGBA")

    # Compute exact diff box offset in 1x canvas coordinates
    fcx_1x = x_off + (fx + fw * 0.5 - ux0) * scale
    fcy_1x = y_off + (fy + fh * 0.5 - uy0) * scale
    diff_x = int(round(fcx_1x - diff_size[0] * 0.5))
    diff_y = int(round(fcy_1x - diff_size[1] * 0.5 + 2.0))

    return SheetAlignment(
        poses_rgba_raw=poses_rgba,
        shifts=shifts,
        union_bbox=(ux0, uy0, ux1, uy1),
        scale=scale,
        canvas_offset=(x_off, y_off),
        idle_face_box_raw=(fx, fy, fw, fh),
        diff_offset=(diff_x, diff_y),
        poses_1x=poses_1x,
    )


# ---------------------------------------------------------------------------
# Step C: Real-Artwork Eye / Mouth Diff Extraction & Face Compositing
# ---------------------------------------------------------------------------
def _detect_eye_centers_in_patch(rgb: np.ndarray, is_closed: bool = False) -> tuple[tuple[float, float], tuple[float, float]]:
    h, w = rgb.shape[:2]
    r = rgb[:, :, 0].astype(np.int16)
    g = rgb[:, :, 1].astype(np.int16)
    b = rgb[:, :, 2].astype(np.int16)
    if is_closed:
        mask = (r < 120) & (g < 115) & (b < 130)
    else:
        mask = ((b - r > 45) & (b > 120)) | ((r < 110) & (g < 110) & (b < 130))
    mask[: int(0.10 * h), :] = False
    mask[int(0.62 * h) :, :] = False
    mask[:, : int(0.06 * w)] = False
    mask[:, int(0.94 * w) :] = False
    mid = w // 2
    ly, lx = np.where(mask[:, :mid])
    ry, rx = np.where(mask[:, mid:])
    lc = (float(lx.mean()), float(ly.mean())) if len(lx) else (w * 0.28, h * 0.36)
    rc = (mid + float(rx.mean()), float(ry.mean())) if len(rx) else (w * 0.72, h * 0.36)
    return lc, rc


def _warp_pose_face_to_idle(
    src_rgba: np.ndarray,
    src_shift: tuple[int, int],
    idle_crop_origin: tuple[float, float],
    crop_w: int,
    crop_h: int,
    idle_eyes: tuple[tuple[float, float], tuple[float, float]],
    src_eyes: tuple[tuple[float, float], tuple[float, float]] | None = None,
) -> np.ndarray:
    """Extract aligned raw face crop of src_rgba matching idle_crop_origin, with optional eye-line similarity refinement."""
    ox, oy = idle_crop_origin
    dx, dy = src_shift
    # Map src coords -> idle raw coords -> crop coords
    base_patch = np.zeros((crop_h, crop_w, 4), dtype=np.uint8)
    sx0 = int(round(ox + dx))
    sy0 = int(round(oy + dy))
    sh, sw = src_rgba.shape[:2]
    x_s0 = max(0, sx0)
    y_s0 = max(0, sy0)
    x_s1 = min(sw, sx0 + crop_w)
    y_s1 = min(sh, sy0 + crop_h)
    if x_s1 > x_s0 and y_s1 > y_s0:
        base_patch[y_s0 - sy0 : y_s1 - sy0, x_s0 - sx0 : x_s1 - sx0] = src_rgba[y_s0:y_s1, x_s0:x_s1]

    if src_eyes is None:
        return base_patch

    # Compute 2D similarity transform aligning src_eyes -> idle_eyes
    il, ir = idle_eyes
    sl, sr = src_eyes
    i_mid = np.array([(il[0] + ir[0]) * 0.5, (il[1] + ir[1]) * 0.5])
    s_mid = np.array([(sl[0] + sr[0]) * 0.5, (sl[1] + sr[1]) * 0.5])
    i_ang = math.atan2(ir[1] - il[1], ir[0] - il[0])
    s_ang = math.atan2(sr[1] - sl[1], sr[0] - sl[0])
    d_ang = i_ang - s_ang
    # Clamp tiny jitter rotation to +-4 deg
    d_ang = max(math.radians(-4.5), min(math.radians(4.5), d_ang))
    i_dist = max(1.0, math.hypot(ir[0] - il[0], ir[1] - il[1]))
    s_dist = max(1.0, math.hypot(sr[0] - sl[0], sr[1] - sl[1]))
    sc = max(0.92, min(1.08, i_dist / s_dist))
    ca, sa = sc * math.cos(d_ang), sc * math.sin(d_ang)
    tx = i_mid[0] - (ca * s_mid[0] - sa * s_mid[1])
    ty = i_mid[1] - (sa * s_mid[0] + ca * s_mid[1])
    M = np.array([[ca, -sa, tx], [sa, ca, ty]], dtype=np.float32)
    warped = cv2.warpAffine(
        base_patch,
        M,
        (crop_w, crop_h),
        flags=cv2.INTER_LANCZOS4,
        borderMode=cv2.BORDER_REPLICATE,
    )
    return warped


def _feathered_ellipse_mask(h: int, w: int, cx: float, cy: float, rx: float, ry: float, feather: float = 4.0) -> np.ndarray:
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    d = np.sqrt(((xx - cx) / max(1.0, rx)) ** 2 + ((yy - cy) / max(1.0, ry)) ** 2)
    inner = max(0.0, 1.0 - feather / max(rx, ry, 2.0))
    m = np.clip((1.0 - d) / max(1e-4, 1.0 - inner), 0.0, 1.0)
    return m * m * (3.0 - 2.0 * m)


def _protect_hair_bangs_mask(sleep_patch_rgb: np.ndarray, crop_h: int) -> np.ndarray:
    """Returns 1.0 over skin/eyes/mouth and 0.0 ONLY over actual forehead hair bangs (detected on closed-eye sleep)."""
    r = sleep_patch_rgb[:, :, 0].astype(np.float32)
    g = sleep_patch_rgb[:, :, 1].astype(np.float32)
    b = sleep_patch_rgb[:, :, 2].astype(np.float32)
    # On sleep_patch (no blue eyes!), cool hair bangs have B >= R - 3 or cool blue outlines (B > R + 12)
    cool_hair = ((b >= r - 3.0) & (r > 130.0)) | ((b > r + 12.0) & (r < 145.0))
    # Keep only hair connected to top forehead edge or upper 42% of patch (bangs hang from top)
    n_lbl, lbls, stats, _ = cv2.connectedComponentsWithStats(cool_hair.astype(np.uint8), connectivity=8)
    bangs = np.zeros_like(cool_hair, dtype=np.float32)
    for idx in range(1, n_lbl):
        y0 = int(stats[idx, cv2.CC_STAT_TOP])
        area = int(stats[idx, cv2.CC_STAT_AREA])
        if y0 <= int(0.18 * crop_h) and area >= 12:
            bangs[lbls == idx] = 1.0
    bangs_soft = cv2.GaussianBlur(bangs, (5, 5), 1.0)
    return np.clip(1.0 - bangs_soft, 0.0, 1.0)


def _feathered_plateau_ellipse(
    h: int, w: int, cx: float, cy: float, rx_core: float, ry_core: float, feather: float = 5.0
) -> np.ndarray:
    """1.0 inside (rx_core, ry_core), smooth fade to 0.0 at (rx_core + feather, ry_core + feather)."""
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    rx_out = rx_core + feather
    ry_out = ry_core + feather
    d_in = np.sqrt(((xx - cx) / max(1.0, rx_core)) ** 2 + ((yy - cy) / max(1.0, ry_core)) ** 2)
    d_out = np.sqrt(((xx - cx) / max(1.0, rx_out)) ** 2 + ((yy - cy) / max(1.0, ry_out)) ** 2)
    t = np.where(d_in <= 1.0, 1.0, np.where(d_out >= 1.0, 0.0, (1.0 - d_out) / max(1e-4, 1.0 - min(rx_core / rx_out, ry_core / ry_out))))
    # Fallback exact linear radial interpolation between d_in==1 and d_out==1
    denom = np.maximum(1e-4, d_in - d_out)
    frac = np.clip((1.0 - d_out) / (1.0 - (d_out / np.maximum(d_in, 1e-4))), 0.0, 1.0)
    m = np.where(d_in <= 1.0, 1.0, np.where(d_out >= 1.0, 0.0, frac))
    return m * m * (3.0 - 2.0 * m)


def _make_diff_output(
    composite_rgb: np.ndarray,
    idle_rgb: np.ndarray,
    alpha_mask_raw: np.ndarray,
    diff_size: tuple[int, int],
) -> Image.Image:
    """Blend outer feather edge seamlessly toward idle_rgb and export crisp 1x diff PNG."""
    # In the outer feather transition (alpha < 0.55), smoothly pull RGB toward idle_rgb to avoid any skin seam
    pull = np.clip(alpha_mask_raw / 0.55, 0.0, 1.0)[:, :, None]
    blended_rgb = idle_rgb * (1.0 - pull) + composite_rgb * pull
    rgba_raw = np.dstack(
        [
            np.clip(np.round(blended_rgb), 0, 255).astype(np.uint8),
            np.clip(np.round(alpha_mask_raw * 255.0), 0, 255).astype(np.uint8),
        ]
    )
    out = resize_premultiplied_rgba(rgba_raw, diff_size[0], diff_size[1], use_area=True)
    arr = np.array(out)
    # Guarantee 0 alpha along 1px border to prevent clipping
    arr[0, :, 3] = 0
    arr[-1, :, 3] = 0
    arr[:, 0, 3] = 0
    arr[:, -1, 3] = 0
    arr[arr[:, :, 3] == 0, :3] = 0
    return Image.fromarray(arr, "RGBA")


def _extract_mouth_center(rgb: np.ndarray, default_xy: tuple[float, float]) -> tuple[float, float]:
    h, w = rgb.shape[:2]
    r = rgb[:, :, 0].astype(np.int16)
    g = rgb[:, :, 1].astype(np.int16)
    mask = (g < 175) & ((r - g) > 14)
    mask[: int(0.58 * h), :] = False
    mask[int(0.95 * h) :, :] = False
    mask[:, : int(0.28 * w)] = False
    mask[:, int(0.72 * w) :] = False
    ys, xs = np.where(mask)
    if len(xs) >= 6:
        return float(xs.mean()), float(ys.mean())
    return default_xy


def generate_diffs_for_sheet(
    aln: SheetAlignment,
    diff_size: tuple[int, int],
    is_s2: bool,
) -> dict[str, Image.Image]:
    """Generate real-artwork eye/mouth diffs aligned directly to the idle face."""
    ux0, uy0, _, _ = aln.union_bbox
    x_off, y_off = aln.canvas_offset
    dx_1x, dy_1x = aln.diff_offset
    dw_1x, dh_1x = diff_size

    raw_ox = ux0 + (dx_1x - x_off) / aln.scale
    raw_oy = uy0 + (dy_1x - y_off) / aln.scale
    crop_w = int(round(dw_1x / aln.scale))
    crop_h = int(round(dh_1x / aln.scale))

    idle_raw = aln.poses_rgba_raw["idle"]
    speak_raw = aln.poses_rgba_raw["speak"]
    sleep_raw = aln.poses_rgba_raw["sleep"]

    idle_patch = _warp_pose_face_to_idle(idle_raw, (0, 0), (raw_ox, raw_oy), crop_w, crop_h, ((0, 0), (0, 0)))
    idle_rgb = idle_patch[:, :, :3].astype(np.float32)

    idle_l_eye, idle_r_eye = _detect_eye_centers_in_patch(idle_patch[:, :, :3], is_closed=False)
    sleep_unwarped = _warp_pose_face_to_idle(sleep_raw, aln.shifts["sleep"], (raw_ox, raw_oy), crop_w, crop_h, (idle_l_eye, idle_r_eye))
    sleep_l_eye, sleep_r_eye = _detect_eye_centers_in_patch(sleep_unwarped[:, :, :3], is_closed=True)
    sleep_patch = _warp_pose_face_to_idle(
        sleep_raw,
        aln.shifts["sleep"],
        (raw_ox, raw_oy),
        crop_w,
        crop_h,
        (idle_l_eye, idle_r_eye),
        (sleep_l_eye, sleep_r_eye),
    )

    speak_unwarped = _warp_pose_face_to_idle(speak_raw, aln.shifts["speak"], (raw_ox, raw_oy), crop_w, crop_h, (idle_l_eye, idle_r_eye))
    speak_l_eye, speak_r_eye = _detect_eye_centers_in_patch(speak_unwarped[:, :, :3], is_closed=is_s2)
    speak_patch = _warp_pose_face_to_idle(
        speak_raw,
        aln.shifts["speak"],
        (raw_ox, raw_oy),
        crop_w,
        crop_h,
        (idle_l_eye, idle_r_eye),
        (speak_l_eye, speak_r_eye),
    )

    # Align speak's mouth center cleanly onto idle's mouth center
    idle_mx, idle_my = _extract_mouth_center(idle_patch[:, :, :3], (crop_w * 0.50, crop_h * 0.74))
    speak_mx, speak_my = _extract_mouth_center(speak_patch[:, :, :3], (idle_mx, idle_my))
    mouth_shift_x = idle_mx - speak_mx
    mouth_shift_y = (idle_my + 2.5) - speak_my
    M_mouth = np.float32([[1.0, 0.0, mouth_shift_x], [0.0, 1.0, mouth_shift_y]])
    speak_mouth_aligned = cv2.warpAffine(
        speak_patch, M_mouth, (crop_w, crop_h), flags=cv2.INTER_LANCZOS4, borderMode=cv2.BORDER_REPLICATE
    )

    # Protect ONLY real bangs detected on closed-eye sleep_patch (never idle's blue iris!)
    bang_protect = _protect_hair_bangs_mask(sleep_patch[:, :, :3], crop_h)

    # Full-coverage eye socket masks so 100% of idle's iris & lashes are occluded cleanly
    eye_rx_core = crop_w * (0.185 if is_s2 else 0.155)
    eye_ry_core = crop_h * (0.215 if is_s2 else 0.190)
    l_eye_mask = _feathered_plateau_ellipse(crop_h, crop_w, idle_l_eye[0], idle_l_eye[1] + 1.5, eye_rx_core, eye_ry_core, feather=6.5) * bang_protect
    r_eye_mask = _feathered_plateau_ellipse(crop_h, crop_w, idle_r_eye[0], idle_r_eye[1] + 1.0, eye_rx_core, eye_ry_core, feather=6.5) * bang_protect
    both_eyes_mask = np.maximum(l_eye_mask, r_eye_mask)

    # Mouth mask
    m_rx_core = crop_w * (0.125 if is_s2 else 0.105)
    m_ry_core = crop_h * (0.135 if is_s2 else 0.120)
    mouth_cy = min(crop_h - 8.0, idle_my + 3.5)
    mouth_mask = _feathered_plateau_ellipse(crop_h, crop_w, idle_mx, mouth_cy, m_rx_core, m_ry_core, feather=6.5)

    # Ensure outer border margin in raw patch fades cleanly to 0 before 1x resize
    border_pad = np.ones((crop_h, crop_w), dtype=np.float32)
    margin = 4
    border_pad[:margin, :] = 0.0
    border_pad[-margin:, :] = 0.0
    border_pad[:, :margin] = 0.0
    border_pad[:, -margin:] = 0.0
    border_pad = cv2.GaussianBlur(border_pad, (5, 5), 1.5)
    both_eyes_mask *= border_pad
    l_eye_mask *= border_pad
    mouth_mask *= border_pad

    diffs: dict[str, Image.Image] = {}
    prefix = "s2" if is_s2 else "s1"

    # 1. blink: real closed eyes from sleep pose on idle face
    sleep_rgb = sleep_patch[:, :, :3].astype(np.float32)
    diffs[f"{prefix}_diff_blink.png"] = _make_diff_output(sleep_rgb, idle_rgb, both_eyes_mask, diff_size)

    # 2. wink: left eye from sleep (S1) or happy curved '^' from speak (S2)
    wink_src = speak_patch[:, :, :3].astype(np.float32) if is_s2 else sleep_rgb
    diffs[f"{prefix}_diff_wink.png"] = _make_diff_output(wink_src, idle_rgb, l_eye_mask, diff_size)

    # 3. mouth_wide: real open mouth from speak pose aligned cleanly to idle's mouth
    speak_m_rgb = speak_mouth_aligned[:, :, :3].astype(np.float32)
    diffs[f"{prefix}_diff_mouth_wide.png"] = _make_diff_output(speak_m_rgb, idle_rgb, mouth_mask, diff_size)

    # 4. mouth_mid: clean 55%-height scaled open mouth from speak composited onto clean inpainted idle mouth skin
    ir, ig, _ = idle_patch[:, :, 0], idle_patch[:, :, 1], idle_patch[:, :, 2]
    smile_ink = ((ig < 175) & ((ir.astype(np.int16) - ig.astype(np.int16)) > 10)).astype(np.uint8)
    smile_ink[: int(crop_h * 0.60), :] = 0
    smile_ink = cv2.dilate(smile_ink, np.ones((5, 5), np.uint8))
    clean_mouth_skin = cv2.inpaint(idle_patch[:, :, :3], smile_ink, 4, cv2.INPAINT_TELEA).astype(np.float32)

    # Find tight bbox of speak's open mouth pixels (reddish/dark mouth interior + outline vs surrounding skin)
    sr, sg, sb = speak_m_rgb[:, :, 0], speak_m_rgb[:, :, 1], speak_m_rgb[:, :, 2]
    # Mouth interior/outline has lower G than skin (G < 182) and R - G > 14, inside mouth_mask
    m_feat = ((sg < 185) & ((sr - sg) > 14.0) & (mouth_mask > 0.25))
    mys, mxs = np.where(m_feat)
    if len(mxs) >= 12:
        mx0, mx1 = max(0, int(mxs.min()) - 2), min(crop_w, int(mxs.max()) + 3)
        my0, my1 = max(0, int(mys.min()) - 2), min(crop_h, int(mys.max()) + 3)
        m_crop = speak_m_rgb[my0:my1, mx0:mx1]
        mw_new = max(6, int(round((mx1 - mx0) * 0.84)))
        mh_new = max(5, int(round((my1 - my0) * 0.56)))
        m_resized = cv2.resize(m_crop, (mw_new, mh_new), interpolation=cv2.INTER_LANCZOS4)
        # Paste into clean_mouth_skin centered cleanly at idle's mouth line
        dst_x0 = int(round(idle_mx - mw_new * 0.5))
        dst_y0 = int(round(idle_my - mh_new * 0.50 - (4.0 if not is_s2 else 1.0)))
        mid_rgb = clean_mouth_skin.copy()
        oval = _feathered_plateau_ellipse(mh_new, mw_new, mw_new * 0.5, mh_new * 0.5, mw_new * 0.36, mh_new * 0.34, feather=max(2.0, mh_new * 0.22))
        x_a, x_b = max(0, dst_x0), min(crop_w, dst_x0 + mw_new)
        y_a, y_b = max(0, dst_y0), min(crop_h, dst_y0 + mh_new)
        if x_b > x_a and y_b > y_a:
            ox_a, oy_a = x_a - dst_x0, y_a - dst_y0
            ox_b, oy_b = ox_a + (x_b - x_a), oy_a + (y_b - y_a)
            w_patch = oval[oy_a:oy_b, ox_a:ox_b, None]
            mid_rgb[y_a:y_b, x_a:x_b] = (
                clean_mouth_skin[y_a:y_b, x_a:x_b] * (1.0 - w_patch) + m_resized[oy_a:oy_b, ox_a:ox_b] * w_patch
            )
    else:
        mid_rgb = clean_mouth_skin.copy()
    mid_mask = _feathered_plateau_ellipse(crop_h, crop_w, idle_mx, idle_my - (2.5 if not is_s2 else 0.0), m_rx_core * 0.90, m_ry_core * 0.80, feather=5.5) * border_pad
    diffs[f"{prefix}_diff_mouth_mid.png"] = _make_diff_output(mid_rgb, idle_rgb, mid_mask, diff_size)

    if not is_s2:
        # 5. s1_diff_listen: luminous catchlight boost on eyes + real cute 'o' mouth from sleep
        sleep_mx, sleep_my = _extract_mouth_center(sleep_patch[:, :, :3], (idle_mx, idle_my))
        M_sleep_m = np.float32([[1.0, 0.0, idle_mx - sleep_mx], [0.0, 1.0, (idle_my - 2.0) - sleep_my]])
        sleep_m_aligned = cv2.warpAffine(sleep_rgb, M_sleep_m, (crop_w, crop_h), flags=cv2.INTER_LANCZOS4, borderMode=cv2.BORDER_REPLICATE)
        o_inner = _feathered_plateau_ellipse(crop_h, crop_w, idle_mx, idle_my - 1.5, m_rx_core * 0.65, m_ry_core * 0.65, feather=4.0)
        listen_m_rgb = clean_mouth_skin * (1.0 - o_inner[:, :, None]) + sleep_m_aligned * o_inner[:, :, None]

        l_iris = _feathered_plateau_ellipse(crop_h, crop_w, idle_l_eye[0], idle_l_eye[1] + 2.0, eye_rx_core * 0.48, eye_ry_core * 0.45, feather=5.0)
        r_iris = _feathered_plateau_ellipse(crop_h, crop_w, idle_r_eye[0], idle_r_eye[1] + 1.5, eye_rx_core * 0.48, eye_ry_core * 0.45, feather=5.0)
        iris_boost = np.maximum(l_iris, r_iris) * bang_protect
        bright_eyes = np.clip(idle_rgb + iris_boost[:, :, None] * np.array([12.0, 28.0, 36.0], dtype=np.float32), 0.0, 255.0)
        listen_rgb = bright_eyes * (1.0 - mouth_mask[:, :, None]) + listen_m_rgb * mouth_mask[:, :, None]
        listen_mask = np.maximum(iris_boost, mouth_mask * 0.95) * border_pad
        diffs["s1_diff_listen.png"] = _make_diff_output(listen_rgb, idle_rgb, listen_mask, diff_size)

        # 6. s1_diff_blush: closed eyes from sleep + rosy cheek blush + shy 'w' mouth
        blush_rgb = sleep_rgb.copy()
        blush_mask = both_eyes_mask.copy()
        for cx_off in (-crop_w * 0.22, crop_w * 0.22):
            bx = idle_mx + cx_off
            by = (idle_l_eye[1] + idle_my) * 0.54 + 2.0
            cheek = _feathered_plateau_ellipse(crop_h, crop_w, bx, by, crop_w * 0.06, crop_h * 0.05, feather=8.0) * bang_protect
            blush_rgb = blush_rgb * (1.0 - cheek[:, :, None] * 0.45) + np.array([255.0, 128.0, 150.0], dtype=np.float32) * (cheek[:, :, None] * 0.45)
            blush_mask = np.maximum(blush_mask, cheek * 0.90)
        blush_arr = blush_rgb * (1.0 - mouth_mask[:, :, None]) + clean_mouth_skin * mouth_mask[:, :, None]
        blush_pil = Image.fromarray(np.clip(np.round(blush_arr), 0, 255).astype(np.uint8), "RGB")
        bd = ImageDraw.Draw(blush_pil)
        w_pts = [
            (idle_mx - 8, idle_my - 2),
            (idle_mx - 4, idle_my + 2),
            (idle_mx, idle_my - 1),
            (idle_mx + 4, idle_my + 2),
            (idle_mx + 8, idle_my - 2),
        ]
        bd.line(w_pts, fill=(148, 78, 82), width=3, joint="curve")
        for cx_off in (-crop_w * 0.22, crop_w * 0.22):
            bx = idle_mx + cx_off
            by = (idle_l_eye[1] + idle_my) * 0.54 + 2.0
            for k in (-5, 0, 5):
                bd.line([(bx + k - 2, by + 4), (bx + k + 2, by - 4)], fill=(238, 102, 124), width=2)
        blush_mask = np.maximum(blush_mask, mouth_mask * 0.90) * border_pad
        diffs["s1_diff_blush.png"] = _make_diff_output(np.array(blush_pil, dtype=np.float32), idle_rgb, blush_mask, diff_size)

        # 7. s1_diff_dizzy: inpainted sleep eyelid skin + crisp spiral @ @ eyes + wavy mouth
        sr2, sg2, sb2 = sleep_patch[:, :, 0], sleep_patch[:, :, 1], sleep_patch[:, :, 2]
        lash_mask = ((sr2 < 125) & (sg2 < 120) & (sb2 < 135)).astype(np.uint8)
        lash_mask[int(crop_h * 0.62) :, :] = 0
        lash_mask = cv2.dilate(lash_mask, np.ones((6, 6), np.uint8))
        clean_eye_skin = cv2.inpaint(sleep_patch[:, :, :3], lash_mask, 6, cv2.INPAINT_TELEA)
        dizzy_arr = clean_eye_skin.astype(np.float32) * (1.0 - mouth_mask[:, :, None]) + clean_mouth_skin * mouth_mask[:, :, None]
        dizzy_pil = Image.fromarray(np.clip(np.round(dizzy_arr), 0, 255).astype(np.uint8), "RGB")
        dd = ImageDraw.Draw(dizzy_pil)
        lash_ink = (68, 42, 46)
        for ex, ey, side in [(idle_l_eye[0], idle_l_eye[1] + 2.0, -1), (idle_r_eye[0], idle_r_eye[1] + 1.5, 1)]:
            pts = []
            for i in range(65):
                t = i / 64.0
                ang = t * 2.5 * 2.0 * math.pi * side
                rad = t * min(eye_rx_core, eye_ry_core) * 0.56
                pts.append((ex + rad * math.cos(ang), ey + rad * math.sin(ang)))
            dd.line(pts, fill=lash_ink, width=3, joint="curve")
        wavy_pts = [
            (idle_mx - 9, idle_my),
            (idle_mx - 4, idle_my - 2),
            (idle_mx, idle_my),
            (idle_mx + 4, idle_my + 3),
            (idle_mx + 9, idle_my - 1),
        ]
        dd.line(wavy_pts, fill=(146, 78, 82), width=3, joint="curve")
        dizzy_mask = np.maximum(both_eyes_mask, mouth_mask) * border_pad
        diffs["s1_diff_dizzy.png"] = _make_diff_output(np.array(dizzy_pil, dtype=np.float32), idle_rgb, dizzy_mask, diff_size)

    return diffs


# ---------------------------------------------------------------------------
# Screen 5 Mini Game Icon (44x44) — Clean Unclipped Chibi Head + Halo + Ears + Bell
# ---------------------------------------------------------------------------
def build_s5_game_icon(s2_aln: SheetAlignment) -> Image.Image:
    idle_raw = s2_aln.poses_rgba_raw["idle"].copy()
    fx, fy, fw, fh = s2_aln.idle_face_box_raw
    # Crop from top of halo down to bottom of gold collar bell; mask out outstretched side sleeves
    cx = fx + fw * 0.50
    top = max(0, int(round(fy - fh * 1.78)))
    bot = min(idle_raw.shape[0], int(round(fy + fh * 1.50)))
    # Restrict width to cat-ear / hair envelope so side sleeves aren't cut across the border
    half_w = int(round(fw * 1.12))
    left = max(0, int(round(cx - half_w)))
    right = min(idle_raw.shape[1], int(round(cx + half_w)))
    head_rgba = idle_raw[top:bot, left:right].copy()
    # Soft circular/oval vignette at bottom shoulders so icon finishes cleanly above bottom edge
    hh, hw = head_rgba.shape[:2]
    yy, xx = np.mgrid[0:hh, 0:hw].astype(np.float32)
    # Keep full upper head/halo/ears (y < 0.78*hh), smoothly taper shoulders & side sleeves
    oval = _feathered_plateau_ellipse(hh, hw, hw * 0.50, hh * 0.45, hw * 0.38, hh * 0.42, feather=max(6.0, hw * 0.12))
    # Preserve top halo & ears completely
    oval[: int(hh * 0.68), :] = np.maximum(oval[: int(hh * 0.68), :], 1.0)
    head_rgba[:, :, 3] = np.clip(np.round(head_rgba[:, :, 3].astype(np.float32) * oval), 0, 255).astype(np.uint8)

    ys, xs = np.where(head_rgba[:, :, 3] > 20)
    cropped = head_rgba[ys.min() : ys.max() + 1, xs.min() : xs.max() + 1]
    ch, cw = cropped.shape[:2]
    sc = min(40.0 / cw, 40.0 / ch)
    nw = max(1, int(round(cw * sc)))
    nh = max(1, int(round(ch * sc)))
    resized = resize_premultiplied_rgba(cropped, nw, nh)

    canvas = Image.new("RGBA", S5_ICON_SIZE, (0, 0, 0, 0))
    canvas.alpha_composite(resized, dest=((S5_ICON_SIZE[0] - nw) // 2, (S5_ICON_SIZE[1] - nh) // 2))
    arr = np.array(canvas)
    arr[0, :, 3] = 0
    arr[-1, :, 3] = 0
    arr[:, 0, 3] = 0
    arr[:, -1, 3] = 0
    arr[arr[:, :, 3] == 0, :3] = 0
    return Image.fromarray(arr, "RGBA")


# ---------------------------------------------------------------------------
# Step D & E: Quantized PNG Saver, Preview Sheets, Anchors & Verifier
# ---------------------------------------------------------------------------
def save_rgba_png(
    img: Image.Image,
    path: Path,
    quantize_colors: int | None = 256,
    prune_specks: bool = False,
) -> None:
    if quantize_colors is not None:
        q = img.quantize(colors=quantize_colors, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE)
        if prune_specks:
            q_rgba = np.array(q.convert("RGBA"))
            idx_arr = np.array(q)
            zero_mask = q_rgba[:, :, 3] == 0
            if np.any(zero_mask):
                zero_idx = int(idx_arr[zero_mask][0])
                for thresh, max_a, max_area in ((0, 255, 3), (20, 64, 4)):
                    n_c, c_lbls, c_stats, _ = cv2.connectedComponentsWithStats(
                        (q_rgba[:, :, 3] > thresh).astype(np.uint8), connectivity=8
                    )
                    for cid in range(1, n_c):
                        if int(c_stats[cid, cv2.CC_STAT_AREA]) <= max_area:
                            m = c_lbls == cid
                            if int(q_rgba[:, :, 3][m].max()) <= max_a:
                                idx_arr[m] = zero_idx
                                q_rgba[m] = 0
                q.putdata(idx_arr.ravel().tolist())
        q.save(path, format="PNG", optimize=True, compress_level=9)
    else:
        img.save(path, format="PNG", optimize=True, compress_level=9)


def build_checkerboard(w: int, h: int, cell: int = 12) -> Image.Image:
    yy, xx = np.mgrid[0:h, 0:w]
    pat = ((xx // cell) + (yy // cell)) % 2
    arr = np.zeros((h, w, 3), dtype=np.uint8)
    arr[pat == 0] = (232, 236, 242)
    arr[pat == 1] = (204, 210, 220)
    return Image.fromarray(arr, "RGB").convert("RGBA")


def build_contact_sheets(s1_diff_off: tuple[int, int], s2_diff_off: tuple[int, int]) -> None:
    PREVIEW_DIR.mkdir(parents=True, exist_ok=True)
    pad = 16

    # --- Sheet 1: S1 Galgame poses on checkerboard & real s1_bg.jpg ---
    s1_bg = Image.open(UI_ASSETS_DIR / "s1_bg.jpg").convert("RGBA")
    s1_poses = ["s1_pose_idle.png", "s1_pose_speak.png", "s1_pose_music_think.png", "s1_pose_sleep.png"]
    s1_labels = ["idle (+wink diff)", "speak (+mouth_wide)", "music_think (+listen)", "sleep"]
    cw, ch = S1_SIZE
    sheet1 = Image.new("RGBA", (4 * cw + 5 * pad, 2 * ch + 3 * pad + 64), (24, 28, 36, 255))
    d1 = ImageDraw.Draw(sheet1)
    d1.text((pad, 10), "Screen 1 Galgame XiaoRui-chan (220x276) - Row 1: Alpha Checkerboard | Row 2: On Real s1_bg.jpg + Diffs", fill=(240, 245, 255, 255))

    for i, (fname, lbl) in enumerate(zip(s1_poses, s1_labels)):
        x = pad + i * (cw + pad)
        y1 = 36
        y2 = 36 + ch + pad + 20
        sprite = Image.open(UI_ASSETS_DIR / fname).convert("RGBA")
        comp = sprite.copy()
        if fname == "s1_pose_idle.png":
            comp.alpha_composite(Image.open(UI_ASSETS_DIR / "s1_diff_wink.png").convert("RGBA"), dest=s1_diff_off)
        elif fname == "s1_pose_speak.png":
            comp.alpha_composite(Image.open(UI_ASSETS_DIR / "s1_diff_mouth_wide.png").convert("RGBA"), dest=s1_diff_off)
        elif fname == "s1_pose_music_think.png":
            comp.alpha_composite(Image.open(UI_ASSETS_DIR / "s1_diff_listen.png").convert("RGBA"), dest=s1_diff_off)

        cb = build_checkerboard(cw, ch)
        cb.alpha_composite(sprite)
        sheet1.alpha_composite(cb, dest=(x, y1))
        d1.text((x, y1 + ch + 4), fname, fill=(170, 225, 255, 255))

        bg_crop = s1_bg.crop((244, 44, 244 + cw, 44 + ch))
        bg_crop.alpha_composite(comp)
        sheet1.alpha_composite(bg_crop, dest=(x, y2))
        d1.text((x, y2 + ch + 4), lbl, fill=(255, 224, 150, 255))

    sheet1.convert("RGB").save(PREVIEW_DIR / "s1_poses_preview.png", format="PNG")

    # --- Sheet 2: S2 ZZZ/P5 Chibi stickers on checkerboard & real s2_bg.jpg ---
    s2_bg = Image.open(UI_ASSETS_DIR / "s2_bg.jpg").convert("RGBA")
    s2_poses = ["s2_pose_idle.png", "s2_pose_speak.png", "s2_pose_music_think.png", "s2_pose_sleep.png"]
    s2_labels = ["idle (+wink diff)", "speak (+mouth_wide)", "music_think (+blink)", "sleep"]
    sw, sh = S2_SIZE
    sheet2 = Image.new("RGBA", (4 * sw + 5 * pad, 2 * sh + 3 * pad + 64), (18, 20, 23, 255))
    d2 = ImageDraw.Draw(sheet2)
    d2.text((pad, 10), "Screen 2 ZZZ/P5 Chibi Sticker (210x250) - Row 1: Checkerboard | Row 2: On Real s2_bg.jpg + Diffs", fill=(0, 229, 255, 255))

    for i, (fname, lbl) in enumerate(zip(s2_poses, s2_labels)):
        x = pad + i * (sw + pad)
        y1 = 36
        y2 = 36 + sh + pad + 20
        sprite = Image.open(UI_ASSETS_DIR / fname).convert("RGBA")
        comp = sprite.copy()
        if fname == "s2_pose_idle.png":
            comp.alpha_composite(Image.open(UI_ASSETS_DIR / "s2_diff_wink.png").convert("RGBA"), dest=s2_diff_off)
        elif fname == "s2_pose_speak.png":
            comp.alpha_composite(Image.open(UI_ASSETS_DIR / "s2_diff_mouth_wide.png").convert("RGBA"), dest=s2_diff_off)
        elif fname == "s2_pose_music_think.png":
            comp.alpha_composite(Image.open(UI_ASSETS_DIR / "s2_diff_blink.png").convert("RGBA"), dest=s2_diff_off)

        cb = build_checkerboard(sw, sh)
        cb.alpha_composite(sprite)
        sheet2.alpha_composite(cb, dest=(x, y1))
        d2.text((x, y1 + sh + 4), fname, fill=(180, 235, 255, 255))

        bg_crop = s2_bg.crop((258, 36, 258 + sw, 36 + sh))
        bg_crop.alpha_composite(comp)
        sheet2.alpha_composite(bg_crop, dest=(x, y2))
        d2.text((x, y2 + sh + 4), lbl, fill=(255, 230, 0, 255))

    sheet2.convert("RGB").save(PREVIEW_DIR / "s2_poses_preview.png", format="PNG")

    # --- Sheet 3: Diffs close-up & s5_game_icon ---
    diffs = [
        ("s1_diff_blink.png", "s1_pose_idle.png", s1_diff_off, "S1 blink"),
        ("s1_diff_listen.png", "s1_pose_idle.png", s1_diff_off, "S1 listen"),
        ("s1_diff_mouth_mid.png", "s1_pose_idle.png", s1_diff_off, "S1 mouth_mid"),
        ("s1_diff_mouth_wide.png", "s1_pose_idle.png", s1_diff_off, "S1 mouth_wide"),
        ("s1_diff_blush.png", "s1_pose_idle.png", s1_diff_off, "S1 blush"),
        ("s1_diff_dizzy.png", "s1_pose_idle.png", s1_diff_off, "S1 dizzy"),
        ("s1_diff_wink.png", "s1_pose_music_think.png", s1_diff_off, "S1 wink on music"),
        ("s2_diff_blink.png", "s2_pose_idle.png", s2_diff_off, "S2 blink"),
        ("s2_diff_mouth_mid.png", "s2_pose_idle.png", s2_diff_off, "S2 mouth_mid"),
        ("s2_diff_mouth_wide.png", "s2_pose_idle.png", s2_diff_off, "S2 mouth_wide"),
        ("s2_diff_wink.png", "s2_pose_idle.png", s2_diff_off, "S2 wink"),
    ]
    cols = 4
    rows = 3
    tile_w, tile_h = 200, 176
    sheet3 = Image.new("RGBA", (cols * tile_w + 5 * pad, rows * tile_h + 4 * pad + 32), (24, 28, 36, 255))
    d3 = ImageDraw.Draw(sheet3)
    d3.text((pad, 8), "Diff Overlays Close-Up (2x Real Face Composited) & s5_game_icon.png (3x + 1x)", fill=(240, 245, 255, 255))

    for idx, (dfname, pfname, offset, label) in enumerate(diffs):
        r, c = divmod(idx, cols)
        x = pad + c * (tile_w + pad)
        y = 32 + pad + r * (tile_h + pad)
        base = Image.open(UI_ASSETS_DIR / pfname).convert("RGBA")
        diff = Image.open(UI_ASSETS_DIR / dfname).convert("RGBA")
        base.alpha_composite(diff, dest=offset)
        fx = max(0, offset[0] - 8)
        fy = max(0, offset[1] - 12)
        crop = base.crop((fx, fy, fx + 96, fy + 76))
        bg_c = build_checkerboard(96, 76, 8)
        bg_c.alpha_composite(crop)
        zoom = bg_c.resize((192, 152), Image.Resampling.NEAREST)
        sheet3.alpha_composite(zoom, dest=(x + 4, y))
        d3.text((x + 4, y + 156), f"{label} ({dfname})", fill=(170, 225, 255, 255))

    x = pad + 3 * (tile_w + pad)
    y = 32 + pad + 2 * (tile_h + pad)
    icon = Image.open(UI_ASSETS_DIR / "s5_game_icon.png").convert("RGBA")
    cb_i = build_checkerboard(44, 44, 6)
    cb_i.alpha_composite(icon)
    sheet3.alpha_composite(cb_i.resize((132, 132), Image.Resampling.NEAREST), dest=(x + 4, y + 10))
    sheet3.alpha_composite(cb_i, dest=(x + 148, y + 54))
    d3.text((x + 4, y + 156), "s5_game_icon.png (3x + 1x)", fill=(255, 230, 120, 255))

    sheet3.convert("RGB").save(PREVIEW_DIR / "diffs_preview.png", format="PNG")


def write_anchors_header(s1_diff_off: tuple[int, int], s2_diff_off: tuple[int, int]) -> None:
    ANCHORS_HEADER.parent.mkdir(parents=True, exist_ok=True)
    content = f"""// SPDX-License-Identifier: Apache-2.0
// Auto-generated by tools/gen_xiaorui_assets.py — do not edit manually.
#ifndef HM_LVGL_UI_XIAORUI_ASSET_ANCHORS_H_
#define HM_LVGL_UI_XIAORUI_ASSET_ANCHORS_H_

namespace hm::ui_assets {{

inline constexpr int kS1PoseWidth = {S1_SIZE[0]};
inline constexpr int kS1PoseHeight = {S1_SIZE[1]};
inline constexpr int kS1DiffWidth = {S1_DIFF_SIZE[0]};
inline constexpr int kS1DiffHeight = {S1_DIFF_SIZE[1]};
inline constexpr int kS1DiffOffsetX = {s1_diff_off[0]};
inline constexpr int kS1DiffOffsetY = {s1_diff_off[1]};

inline constexpr int kS2PoseWidth = {S2_SIZE[0]};
inline constexpr int kS2PoseHeight = {S2_SIZE[1]};
inline constexpr int kS2DiffWidth = {S2_DIFF_SIZE[0]};
inline constexpr int kS2DiffHeight = {S2_DIFF_SIZE[1]};
inline constexpr int kS2DiffOffsetX = {s2_diff_off[0]};
inline constexpr int kS2DiffOffsetY = {s2_diff_off[1]};

inline constexpr int kS5GameIconWidth = {S5_ICON_SIZE[0]};
inline constexpr int kS5GameIconHeight = {S5_ICON_SIZE[1]};

}}  // namespace hm::ui_assets

#endif  // HM_LVGL_UI_XIAORUI_ASSET_ANCHORS_H_
"""
    ANCHORS_HEADER.write_text(content, encoding="utf-8")


def _parse_anchors_header() -> tuple[tuple[int, int], tuple[int, int]]:
    text = ANCHORS_HEADER.read_text(encoding="utf-8")
    vals: dict[str, int] = {}
    for line in text.splitlines():
        if "inline constexpr int k" in line and "=" in line:
            name = line.split("k", 1)[1].split("=", 1)[0].strip()
            val = int(line.split("=", 1)[1].rstrip("; ").strip())
            vals[name] = val
    return (
        (vals["S1DiffOffsetX"], vals["S1DiffOffsetY"]),
        (vals["S2DiffOffsetX"], vals["S2DiffOffsetY"]),
    )


def is_baseline_jpeg_sof0(data: bytes) -> bool:
    if len(data) < 4 or data[0:2] != b"\xff\xd8":
        return False
    pos = 2
    while pos + 3 < len(data):
        if data[pos] != 0xFF:
            pos += 1
            continue
        while pos < len(data) and data[pos] == 0xFF:
            pos += 1
        if pos >= len(data):
            break
        marker = data[pos]
        pos += 1
        if marker in (0xD8, 0xD9, 0x00) or (0xD0 <= marker <= 0xD7):
            continue
        if pos + 2 > len(data):
            break
        seg_len = struct.unpack(">H", data[pos : pos + 2])[0]
        if seg_len < 2 or pos + seg_len > len(data):
            break
        if marker == 0xC0:
            return True
        if marker == 0xC2:
            return False
        pos += seg_len
    return False


def verify_assets() -> int:
    errors: list[str] = []
    if not UI_ASSETS_DIR.is_dir():
        print(f"ERROR: Missing UI assets directory: {UI_ASSETS_DIR}", file=sys.stderr)
        return 1
    if not ANCHORS_HEADER.is_file():
        errors.append(f"Missing anchors header: {ANCHORS_HEADER}")
        s1_off, s2_off = (72, 101), (65, 88)
    else:
        s1_off, s2_off = _parse_anchors_header()

    total_bytes = 0
    actual_files = {p.name: p for p in sorted(UI_ASSETS_DIR.iterdir()) if p.is_file()}

    for name, (exp_w, exp_h, exp_fmt) in EXPECTED_SPECS.items():
        asset_key = f"ui/{name}"
        if len(asset_key) > MAX_ASSET_NAME_LEN:
            errors.append(f"{asset_key}: asset key length {len(asset_key)} > {MAX_ASSET_NAME_LEN}")
        path = actual_files.get(name)
        if path is None:
            errors.append(f"{name}: missing required asset file")
            continue
        data = path.read_bytes()
        total_bytes += len(data)
        if len(data) == 0:
            errors.append(f"{name}: empty file")
            continue

        try:
            with Image.open(path) as im:
                if im.format != exp_fmt:
                    errors.append(f"{name}: format {im.format} != {exp_fmt}")
                if im.size != (exp_w, exp_h):
                    errors.append(f"{name}: dimensions {im.size} != {(exp_w, exp_h)}")
                if exp_fmt == "JPEG":
                    if not is_baseline_jpeg_sof0(data):
                        errors.append(f"{name}: JPEG is not Baseline SOF0")
                elif exp_fmt == "PNG":
                    rgba = im.convert("RGBA")
                    arr = np.array(rgba)
                    alpha = arr[:, :, 3]
                    if int(alpha.min()) == 255:
                        errors.append(f"{name}: PNG lacks transparent background (min alpha == 255)")
                    if int(alpha.max()) == 0:
                        errors.append(f"{name}: PNG is completely transparent (max alpha == 0)")

                    # Verify zero green-screen spill on cutout pose edges & zero opaque green pockets
                    if "_pose_" in name or name == "s5_game_icon.png":
                        edge = (alpha > 8) & (alpha < 245)
                        ex = arr[:, :, 1].astype(np.int16) - np.maximum(arr[:, :, 0], arr[:, :, 2]).astype(np.int16)
                        bad_edge_green = int(((ex > 24) & edge).sum())
                        if bad_edge_green > 0:
                            errors.append(f"{name}: {bad_edge_green} edge pixels still have green spill (G - max(R,B) > 24)")
                        hsv = cv2.cvtColor(arr[:, :, :3], cv2.COLOR_RGB2HSV)
                        H = hsv[:, :, 0]
                        S = hsv[:, :, 1]
                        bad_opaque_green = int(
                            (
                                (alpha > 8)
                                & (H >= 44)
                                & (H <= 84)
                                & (ex > 35)
                                & ((S >= 100) | (ex > 40))
                            ).sum()
                        )
                        if bad_opaque_green > 0:
                            errors.append(
                                f"{name}: {bad_opaque_green} pixels still contain trapped green-screen pockets (H in [44,84], ex > 35)"
                            )
                        if "_pose_" in name:
                            n_sp, _, sp_stats, _ = cv2.connectedComponentsWithStats((alpha > 20).astype(np.uint8), connectivity=8)
                            tiny_specks = sum(1 for cid in range(1, n_sp) if int(sp_stats[cid, cv2.CC_STAT_AREA]) <= 3)
                            if tiny_specks > 0:
                                errors.append(f"{name}: {tiny_specks} disconnected tiny alpha specks (area <= 3) remain")

                    if "_diff_" in name or name == "s5_game_icon.png":
                        border_max = max(
                            int(alpha[0, :].max()),
                            int(alpha[-1, :].max()),
                            int(alpha[:, 0].max()),
                            int(alpha[:, -1].max()),
                        )
                        if border_max > 0:
                            errors.append(f"{name}: 1px border has non-zero alpha ({border_max}) — clipping risk")
        except Exception as exc:
            errors.append(f"{name}: failed to decode image ({exc})")

    # Verify diff overlay seam & pose face alignment
    for prefix, diff_off, diff_sz in [
        ("s1", s1_off, S1_DIFF_SIZE),
        ("s2", s2_off, S2_DIFF_SIZE),
    ]:
        idle_p = UI_ASSETS_DIR / f"{prefix}_pose_idle.png"
        speak_p = UI_ASSETS_DIR / f"{prefix}_pose_speak.png"
        music_p = UI_ASSETS_DIR / f"{prefix}_pose_music_think.png"
        if not (idle_p.is_file() and speak_p.is_file() and music_p.is_file()):
            continue
        idle = np.array(Image.open(idle_p).convert("RGBA"), dtype=np.float32)
        music = np.array(Image.open(music_p).convert("RGBA"), dtype=np.float32)
        dx, dy = diff_off
        dw, dh = diff_sz
        # Check face skin/chin alignment between idle and music_think inside diff box
        blink_a = np.array(Image.open(UI_ASSETS_DIR / f"{prefix}_diff_blink.png").convert("RGBA"))[:, :, 3]
        # Outer feather boundary check: composited delta on low-alpha outer ring (alpha 8..45) must be <= 4.0
        seam_ring = (blink_a >= 8) & (blink_a <= 45)
        if np.any(seam_ring):
            blink_rgb = np.array(Image.open(UI_ASSETS_DIR / f"{prefix}_diff_blink.png").convert("RGBA"), dtype=np.float32)[:, :, :3]
            weight = (blink_a[seam_ring].astype(np.float32) / 255.0)[:, None]
            seam_err = float((weight * np.abs(blink_rgb[seam_ring] - idle[dy : dy + dh, dx : dx + dw, :3][seam_ring])).mean())
            if seam_err > 4.0:
                errors.append(f"{prefix}_diff_blink: outer feather ring composited seam delta {seam_err:.2f} > 4.0")
        # Check chin/nose alignment between idle and music_think
        nose_slice = slice(dy + int(dh * 0.50), dy + int(dh * 0.65)), slice(dx + int(dw * 0.35), dx + int(dw * 0.65))
        nose_diff = float(np.abs(idle[nose_slice][:, :, :3] - music[nose_slice][:, :, :3]).mean())
        if nose_diff > 18.0:
            errors.append(f"{prefix}: idle vs music_think nose-bridge alignment delta {nose_diff:.2f} > 18.0")

    extra = sorted(set(actual_files.keys()) - set(EXPECTED_SPECS.keys()))
    if extra:
        errors.append(f"Unexpected extra files in {UI_ASSETS_DIR}: {extra}")

    if total_bytes > MAX_TOTAL_BYTES:
        errors.append(f"Total compressed size {total_bytes} B exceeds budget {MAX_TOTAL_BYTES} B")

    if errors:
        print("ASSET VERIFY FAILED:", file=sys.stderr)
        for e in errors:
            print("  - " + e, file=sys.stderr)
        return 1

    print(
        f"ASSET VERIFY PASSED: {len(EXPECTED_SPECS)} files, "
        f"total={total_bytes} bytes ({total_bytes / 1024:.1f} KB <= {MAX_TOTAL_BYTES // 1024} KB)"
    )
    return 0


def generate_all() -> None:
    UI_ASSETS_DIR.mkdir(parents=True, exist_ok=True)

    # Step A: Backdrops (4:4:4 crisp chroma, Baseline SOF0)
    build_backdrop_jpeg(RAW_S1_BG, UI_ASSETS_DIR / "s1_bg.jpg", S1_BG_SIZE, quality=92)
    build_backdrop_jpeg(RAW_S2_BG, UI_ASSETS_DIR / "s2_bg.jpg", S2_BG_SIZE, quality=90)

    # Step B: S1 & S2 Chroma-Key + De-spill + Uniform Face Alignment
    s1_aln = align_and_scale_sheet(
        RAW_S1_SHEET, S1_SIZE, S1_DIFF_SIZE, is_s2_sticker=False, bottom_flush=True
    )
    s2_aln = align_and_scale_sheet(
        RAW_S2_SHEET, S2_SIZE, S2_DIFF_SIZE, is_s2_sticker=True, bottom_flush=False
    )

    for pose, img in s1_aln.poses_1x.items():
        save_rgba_png(img, UI_ASSETS_DIR / f"s1_pose_{pose}.png", quantize_colors=None, prune_specks=True)
    for pose, img in s2_aln.poses_1x.items():
        save_rgba_png(img, UI_ASSETS_DIR / f"s2_pose_{pose}.png", quantize_colors=None, prune_specks=True)

    # Step C: Real-Artwork Eye & Mouth Diff Extraction
    s1_diffs = generate_diffs_for_sheet(s1_aln, S1_DIFF_SIZE, is_s2=False)
    for fname, img in s1_diffs.items():
        save_rgba_png(img, UI_ASSETS_DIR / fname, quantize_colors=None)

    s2_diffs = generate_diffs_for_sheet(s2_aln, S2_DIFF_SIZE, is_s2=True)
    for fname, img in s2_diffs.items():
        save_rgba_png(img, UI_ASSETS_DIR / fname, quantize_colors=None)

    # Screen 5 game icon from real s2_pose_idle head
    save_rgba_png(build_s5_game_icon(s2_aln), UI_ASSETS_DIR / "s5_game_icon.png", quantize_colors=None)

    # Step D/E: Anchors header & High-fidelity Preview Sheets
    write_anchors_header(s1_aln.diff_offset, s2_aln.diff_offset)
    build_contact_sheets(s1_aln.diff_offset, s2_aln.diff_offset)

    print(
        f"Alignment summary: S1 scale={s1_aln.scale:.4f} diff_off={s1_aln.diff_offset} shifts={s1_aln.shifts} | "
        f"S2 scale={s2_aln.scale:.4f} diff_off={s2_aln.diff_offset} shifts={s2_aln.shifts}"
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate or verify XiaoRui-chan UI assets.")
    parser.add_argument("--verify", action="store_true", help="Verify generated assets and size budget.")
    args = parser.parse_args()

    if args.verify:
        return verify_assets()

    generate_all()
    rc = verify_assets()
    if rc == 0:
        for name in EXPECTED_SPECS:
            p = UI_ASSETS_DIR / name
            print(f"  {name:26s} {p.stat().st_size:7d} B")
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
