#!/usr/bin/env python3
"""Pack index.json, srmodels.bin (WakeNet9), and CJK cbin font into an
ESP32-S3 mmap_assets partition image (`assets.bin` flashed at 0x800000).
"""

import argparse
import json
import os
import struct
import sys


def pack_assets(output_path: str, font_path: str | None, srmodels_path: str | None) -> None:
    files: list[tuple[str, bytes]] = []
    index: dict[str, object] = {"version": 1}

    if srmodels_path:
        fname = os.path.basename(srmodels_path)
        with open(srmodels_path, "rb") as f:
            files.append((fname, f.read()))
        index["srmodels"] = fname

    if font_path:
        fname = os.path.basename(font_path)
        with open(font_path, "rb") as f:
            files.append((fname, f.read()))
        index["text_font"] = fname

    index_bytes = json.dumps(index, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    files.insert(0, ("index.json", index_bytes))

    table = bytearray()
    payload = bytearray()
    offset = 0
    for name, data in files:
        name_b = name.encode("utf-8")
        if len(name_b) >= 32:
            raise ValueError(f"Asset filename too long (>= 32 bytes): {name}")
        name_padded = name_b + b"\x00" * (32 - len(name_b))
        table += struct.pack("<32sIIHH", name_padded, len(data), offset, 0, 0)
        payload += b"ZZ" + data
        offset += 2 + len(data)

    body = bytes(table) + bytes(payload)
    # Unsigned-byte sum masked to 16 bits, matching esp_mmap_assets and Xtensa
    # AssetsPartition::CalcChecksum16 (char is unsigned on xtensa-esp32s3-elf).
    checksum = sum(body) & 0xFFFF
    header = struct.pack("<III", len(files), checksum, len(body))

    with open(output_path, "wb") as out:
        out.write(header)
        out.write(body)

    print(f"Packed {len(files)} file(s) -> {output_path} ({len(header) + len(body)} bytes, chksum=0x{checksum:04x})")


def main() -> int:
    ap = argparse.ArgumentParser(description="Build Home Mate ESP32 assets.bin")
    ap.add_argument("-o", "--output", default="assets.bin", help="Output binary path")
    ap.add_argument("--font", help="Path to LVGL cbin font (e.g. font_noto_sans_common_20_4.bin)")
    ap.add_argument("--srmodels", help="Path to ESP-SR srmodels.bin (WakeNet9)")
    args = ap.parse_args()
    if not args.font and not args.srmodels:
        print("Error: specify at least --font or --srmodels", file=sys.stderr)
        return 2
    pack_assets(args.output, args.font, args.srmodels)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
