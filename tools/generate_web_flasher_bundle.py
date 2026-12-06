#!/usr/bin/env python3
"""Generate same-origin ESP Web Tools manifests & firmware bundles for all 3 ESP32-S3 boards.

Reads ESP-IDF `flasher_args.json` from `build-chd`, `build-cube`, and `build-headless`
(or custom directories via CLI flags) and emits a self-contained static directory ready
for same-origin hosting (e.g. `https://harness.fan/firmware/esp32/`) with zero CORS issues:

  <out>/
    manifest-chd-lcd35.json       (standard ESP Web Tools manifest)
    manifest-cube-1.54tft.json    (standard ESP Web Tools manifest)
    manifest-headless.json        (standard ESP Web Tools manifest)
    boards.json                   (structured metadata + SHA-256 + offsets for site UI)
    SHA256SUMS.txt                (all firmware parts + manifests)
    chd-lcd35/{bootloader.bin, partition-table.bin, ota_data_initial.bin, home-mate-gateway-esp32.bin}
    cube-1.54tft/{...}
    headless/{...}

Safety invariants enforced by this generator:
  - Target chip MUST be `esp32s3` with `16MB` flash.
  - Flash offsets MUST match the 4 safe app/boot slots (`0x0`, `0x8000`, `0xd000`, `0x20000`).
  - NEVER includes `0x9000` (NVS Wi-Fi/config) or `0x800000` (assets/WakeNet9/fonts) and
    sets `"new_install_prompt_erase": false` so existing user credentials and assets stay intact.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

ALLOWED_OFFSETS = {0x0, 0x8000, 0xD000, 0x20000}
FORBIDDEN_OFFSETS = {0x9000, 0xF000, 0x800000}

BOARD_SPECS = [
    {
        "id": "chd-lcd35",
        "default_build_dir": "build-chd",
        "profile": "chd-esp32s3-box-lcd35",
        "manifest_name": "Home Mate ESP32-S3 Gateway (CHD 3.5-inch LCD)",
        "title_zh": "CHD 3.5 寸纸墨屏（chd-lcd35）",
        "title_en": "CHD 3.5\" Paper-and-Ink Display (chd-lcd35)",
        "summary_zh": "480x320 ST7796 横屏 + FT6336 触控 + ES8311/ES7210 硬件参考全双工 S2S + DisplayImage 投屏",
        "summary_en": "480x320 ST7796 landscape + FT6336 touch + ES8311/ES7210 HW-ref Full-Duplex S2S + DisplayImage",
        "duplex": "full",
        "aec_owner": "device",
        "display_tier": "3.5\" 480x320",
    },
    {
        "id": "cube-1.54tft",
        "default_build_dir": "build-cube",
        "profile": "xingzhi-cube-1.54tft",
        "manifest_name": "Home Mate ESP32-S3 Gateway (Xingzhi Cube 1.54-inch TFT)",
        "title_zh": "星智 CubeBox 1.54 寸屏（cube-1.54tft）",
        "title_en": "Xingzhi CubeBox 1.54\" TFT (cube-1.54tft)",
        "summary_zh": "240x240 ST7789 伙伴屏 + DisplayImage 投屏 + 三物理键 + 半双工网关",
        "summary_en": "240x240 ST7789 companion screen + DisplayImage + 3 physical buttons + half-duplex gateway",
        "duplex": "half",
        "aec_owner": "none",
        "display_tier": "1.54\" 240x240",
    },
    {
        "id": "headless",
        "default_build_dir": "build-headless",
        "profile": "esp32s3-headless",
        "manifest_name": "Home Mate ESP32-S3 Gateway (Headless)",
        "title_zh": "无屏通用 ESP32-S3（headless）",
        "title_en": "Generic Headless ESP32-S3 (headless)",
        "summary_zh": "零 LVGL 极致精简构建 + Simplex I2S + BOOT 键 + 可选 WS2812/GPIO 状态灯",
        "summary_en": "Zero-LVGL minimal build + Simplex I2S + BOOT button + optional WS2812/GPIO status LED",
        "duplex": "half",
        "aec_owner": "none",
        "display_tier": "None (Zero LVGL)",
    },
]


def detect_project_version(repo_root: Path = ROOT) -> str:
    cmake = (repo_root / "CMakeLists.txt").read_text(encoding="utf-8")
    m = re.search(r'set\(\s*PROJECT_VER\s+"([^"]+)"\s*\)', cmake)
    if not m:
        raise RuntimeError(f"Could not find PROJECT_VER in {repo_root / 'CMakeLists.txt'}")
    ver = m.group(1).strip()
    return ver if ver.startswith("v") else f"v{ver}"


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def parse_flasher_args(build_dir: Path) -> tuple[dict, list[tuple[int, Path]]]:
    args_path = build_dir / "flasher_args.json"
    if not args_path.is_file():
        raise FileNotFoundError(f"Missing flasher_args.json in {build_dir}")
    doc = json.loads(args_path.read_text(encoding="utf-8"))

    chip = str(doc.get("extra_esptool_args", {}).get("chip", "")).strip().lower()
    if chip != "esp32s3":
        raise ValueError(f"{args_path}: expected chip 'esp32s3', got '{chip}'")

    flash_size = str(doc.get("flash_settings", {}).get("flash_size", "")).strip().upper()
    if flash_size != "16MB":
        raise ValueError(f"{args_path}: expected flash_size '16MB', got '{flash_size}'")

    flash_files = doc.get("flash_files")
    if not isinstance(flash_files, dict) or not flash_files:
        raise ValueError(f"{args_path}: missing or empty flash_files")

    parts: list[tuple[int, Path]] = []
    for raw_offset, rel_file in flash_files.items():
        offset = int(str(raw_offset).strip(), 0)
        if offset in FORBIDDEN_OFFSETS:
            raise ValueError(f"{args_path}: forbidden partition offset {hex(offset)} ({rel_file})")
        if offset not in ALLOWED_OFFSETS:
            raise ValueError(
                f"{args_path}: unexpected flash offset {hex(offset)} ({rel_file}); "
                f"allowed: {[hex(x) for x in sorted(ALLOWED_OFFSETS)]}"
            )
        src = (build_dir / str(rel_file)).resolve()
        if not src.is_file() or src.stat().st_size == 0:
            raise FileNotFoundError(f"{args_path}: missing or empty binary {src}")
        parts.append((offset, src))

    parts.sort(key=lambda item: item[0])
    seen_offsets = {off for off, _ in parts}
    if seen_offsets != ALLOWED_OFFSETS:
        missing = sorted(ALLOWED_OFFSETS - seen_offsets)
        raise ValueError(f"{args_path}: missing required offsets {[hex(x) for x in missing]}")

    return doc, parts


def generate_bundle(
    out_dir: Path,
    version: str,
    board_dirs: dict[str, Path],
) -> dict:
    stage_dir = out_dir.parent / f".{out_dir.name}.stage"
    if stage_dir.exists():
        shutil.rmtree(stage_dir)
    stage_dir.mkdir(parents=True, exist_ok=True)

    checksum_entries: list[tuple[str, str]] = []
    boards_meta: list[dict] = []

    for spec in BOARD_SPECS:
        bid = spec["id"]
        bdir = board_dirs[bid]
        doc, parts = parse_flasher_args(bdir)

        dest_board = stage_dir / bid
        dest_board.mkdir(parents=True, exist_ok=True)

        manifest_parts = []
        meta_parts = []
        total_bytes = 0
        for offset, src in parts:
            fname = src.name
            rel_path = f"{bid}/{fname}"
            raw = src.read_bytes()
            (dest_board / fname).write_bytes(raw)
            digest = sha256_bytes(raw)
            checksum_entries.append((rel_path, digest))
            total_bytes += len(raw)
            manifest_parts.append({"path": rel_path, "offset": offset})
            meta_parts.append(
                {
                    "path": rel_path,
                    "offset": offset,
                    "offset_hex": hex(offset),
                    "size_bytes": len(raw),
                    "sha256": digest,
                }
            )

        manifest_doc = {
            "name": spec["manifest_name"],
            "version": version,
            "new_install_prompt_erase": False,
            "builds": [
                {
                    "chipFamily": "ESP32-S3",
                    "parts": manifest_parts,
                }
            ],
        }
        manifest_file = f"manifest-{bid}.json"
        manifest_bytes = (json.dumps(manifest_doc, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
        (stage_dir / manifest_file).write_bytes(manifest_bytes)
        checksum_entries.append((manifest_file, sha256_bytes(manifest_bytes)))

        boards_meta.append(
            {
                "id": bid,
                "profile": spec["profile"],
                "manifest": manifest_file,
                "title_zh": spec["title_zh"],
                "title_en": spec["title_en"],
                "summary_zh": spec["summary_zh"],
                "summary_en": spec["summary_en"],
                "duplex": spec["duplex"],
                "aec_owner": spec["aec_owner"],
                "display_tier": spec["display_tier"],
                "flash_settings": doc.get("flash_settings", {}),
                "total_bytes": total_bytes,
                "parts": meta_parts,
            }
        )

    boards_doc = {
        "version": version,
        "chip_family": "ESP32-S3",
        "hardware_requirement": "ESP32-S3 + 16 MB QIO Flash + 8 MB OPI PSRAM",
        "preserves_nvs": True,
        "preserves_assets": True,
        "boards": boards_meta,
    }
    boards_bytes = (json.dumps(boards_doc, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    (stage_dir / "boards.json").write_bytes(boards_bytes)
    checksum_entries.append(("boards.json", sha256_bytes(boards_bytes)))

    checksum_entries.sort(key=lambda item: item[0])
    sums_text = "".join(f"{digest}  {rel}\n" for rel, digest in checksum_entries)
    (stage_dir / "SHA256SUMS.txt").write_text(sums_text, encoding="utf-8")

    if out_dir.exists():
        shutil.rmtree(out_dir)
    stage_dir.rename(out_dir)
    return boards_doc


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Generate ESP Web Tools manifests and same-origin firmware bundle")
    ap.add_argument("--out", default=str(ROOT / "build-web-flasher"), help="Output directory")
    ap.add_argument("--version", default="", help="Version tag (default: CMakeLists.txt PROJECT_VER)")
    ap.add_argument("--build-chd", default=str(ROOT / "build-chd"), help="Build dir for chd-lcd35")
    ap.add_argument("--build-cube", default=str(ROOT / "build-cube"), help="Build dir for cube-1.54tft")
    ap.add_argument("--build-headless", default=str(ROOT / "build-headless"), help="Build dir for headless")
    args = ap.parse_args(argv)

    version = args.version.strip() or detect_project_version(ROOT)
    board_dirs = {
        "chd-lcd35": Path(args.build_chd),
        "cube-1.54tft": Path(args.build_cube),
        "headless": Path(args.build_headless),
    }
    out_dir = Path(args.out)
    boards_doc = generate_bundle(out_dir, version, board_dirs)
    print(f"PASS  ESP32 web flasher bundle generated -> {out_dir} (version={boards_doc['version']})")
    for b in boards_doc["boards"]:
        print(f"      {b['id']:14s} {b['manifest']:28s} {b['total_bytes']:>10,} B ({len(b['parts'])} parts)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
