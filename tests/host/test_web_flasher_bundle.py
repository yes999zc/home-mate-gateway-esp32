#!/usr/bin/env python3
"""Offline host unit tests for tools/generate_web_flasher_bundle.py."""

from __future__ import annotations

import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import generate_web_flasher_bundle as gen  # noqa: E402


def make_synthetic_build_dir(base: Path, name: str, chip: str = "esp32s3", flash_size: str = "16MB",
                             extra_files: dict[str, str] | None = None) -> Path:
    bdir = base / name
    (bdir / "bootloader").mkdir(parents=True)
    (bdir / "partition_table").mkdir(parents=True)
    (bdir / "bootloader" / "bootloader.bin").write_bytes(f"boot-{name}".encode())
    (bdir / "partition_table" / "partition-table.bin").write_bytes(f"part-{name}".encode())
    (bdir / "ota_data_initial.bin").write_bytes(f"ota-{name}".encode())
    (bdir / "home-mate-gateway-esp32.bin").write_bytes(f"app-{name}".encode() * 128)
    flash_files = {
        "0x0": "bootloader/bootloader.bin",
        "0x8000": "partition_table/partition-table.bin",
        "0xd000": "ota_data_initial.bin",
        "0x20000": "home-mate-gateway-esp32.bin",
    }
    if extra_files:
        for off, rel in extra_files.items():
            p = bdir / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b"extra-payload")
            flash_files[off] = rel
    doc = {
        "flash_settings": {"flash_mode": "dio", "flash_size": flash_size, "flash_freq": "80m"},
        "flash_files": flash_files,
        "extra_esptool_args": {"chip": chip},
    }
    (bdir / "flasher_args.json").write_text(json.dumps(doc), encoding="utf-8")
    return bdir


class TestWebFlasherBundle(unittest.TestCase):
    def test_detect_project_version(self):
        ver = gen.detect_project_version(ROOT)
        self.assertTrue(ver.startswith("v"), ver)

    def test_generate_three_board_manifests_and_checksums(self):
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            board_dirs = {
                "chd-lcd35": make_synthetic_build_dir(tmp, "build-chd"),
                "cube-1.54tft": make_synthetic_build_dir(tmp, "build-cube"),
                "headless": make_synthetic_build_dir(tmp, "build-headless"),
            }
            out = tmp / "web-flasher"
            doc = gen.generate_bundle(out, "v0.1.2", board_dirs)
            self.assertEqual(doc["version"], "v0.1.2")
            self.assertEqual([b["id"] for b in doc["boards"]], ["chd-lcd35", "cube-1.54tft", "headless"])

            sums = {}
            for line in (out / "SHA256SUMS.txt").read_text(encoding="utf-8").splitlines():
                digest, rel = line.split("  ", 1)
                sums[rel] = digest
                self.assertEqual(hashlib.sha256((out / rel).read_bytes()).hexdigest(), digest)

            for bid in ("chd-lcd35", "cube-1.54tft", "headless"):
                mpath = out / f"manifest-{bid}.json"
                self.assertIn(f"manifest-{bid}.json", sums)
                manifest = json.loads(mpath.read_text(encoding="utf-8"))
                self.assertEqual(manifest["version"], "v0.1.2")
                self.assertFalse(manifest["new_install_prompt_erase"])
                self.assertEqual(len(manifest["builds"]), 1)
                build = manifest["builds"][0]
                self.assertEqual(build["chipFamily"], "ESP32-S3")
                offsets = [p["offset"] for p in build["parts"]]
                self.assertEqual(offsets, [0x0, 0x8000, 0xD000, 0x20000])
                for part in build["parts"]:
                    self.assertTrue((out / part["path"]).is_file())
                    self.assertIn(part["path"], sums)

    def test_rejects_nvs_or_assets_overwrite_and_wrong_chip(self):
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            bad_nvs = make_synthetic_build_dir(tmp, "bad-nvs", extra_files={"0x9000": "nvs.bin"})
            with self.assertRaisesRegex(ValueError, "forbidden partition offset 0x9000"):
                gen.parse_flasher_args(bad_nvs)

            bad_assets = make_synthetic_build_dir(tmp, "bad-assets", extra_files={"0x800000": "assets.bin"})
            with self.assertRaisesRegex(ValueError, "forbidden partition offset 0x800000"):
                gen.parse_flasher_args(bad_assets)

            bad_chip = make_synthetic_build_dir(tmp, "bad-chip", chip="esp32c3")
            with self.assertRaisesRegex(ValueError, "expected chip 'esp32s3'"):
                gen.parse_flasher_args(bad_chip)

            bad_flash = make_synthetic_build_dir(tmp, "bad-flash", flash_size="8MB")
            with self.assertRaisesRegex(ValueError, "expected flash_size '16MB'"):
                gen.parse_flasher_args(bad_flash)


if __name__ == "__main__":
    unittest.main()
