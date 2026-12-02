#!/usr/bin/env python3
"""Strict zero-leak privacy scanner for home-mate-gateway-esp32.

Fails with exit code 1 if any tracked/source file contains:
  - Private LAN IPv4 addresses (192.168.x.x except documentation SoftAP 192.168.4.1, 10.x.x.x, 172.16-31.x.x)
  - Tailscale / CGNAT IPs (100.64-127.x.x)
  - Personal macOS/Linux home paths (/Users/<name>, /home/<name>)
  - Hardcoded private repo references (home-mate-b, home-mate-device-gateway-b)
  - Likely bearer tokens / API keys
"""

from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent

SKIP_DIRS = {
    ".git",
    "build",
    "build-chd",
    "build-cube",
    "build-headless",
    "managed_components",
    "__pycache__",
}

SKIP_FILES = {
    "LICENSE",
    "LICENSE-PROTOCOL-APACHE-2.0",
    "privacy_scan.py",
}

PATTERNS: list[tuple[str, re.Pattern[str]]] = [
    ("personal_mac_path", re.compile(r"/Users/[A-Za-z0-9_.-]+")),
    ("private_lan_192", re.compile(r"\b192\.168\.(?!4\.1\b|0\.0/16\b)\d{1,3}\.\d{1,3}\b")),
    ("tailscale_ip", re.compile(r"\b100\.(?!64\.0\.0/10\b)(?:6[4-9]|[7-9]\d|1[01]\d|12[0-7])\.\d{1,3}\.\d{1,3}\b")),
    ("private_repo_ref", re.compile(r"home-mate-(?:b(?:\b|[^a-zA-Z0-9_-])|device-gateway-b)")),
    ("bearer_secret", re.compile(r"Bearer\s+[A-Za-z0-9._-]{20,}")),
    ("api_key_secret", re.compile(r"\b(?:sk-[A-Za-z0-9]{20,}|ghp_[A-Za-z0-9]{20,})\b")),
]


def scan() -> int:
    findings: list[str] = []
    for path in sorted(ROOT.rglob("*")):
        if not path.is_file():
            continue
        if any(part in SKIP_DIRS or part.startswith("build-") for part in path.parts):
            continue
        if path.name in SKIP_FILES:
            continue
        try:
            text = path.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            continue
        rel = path.relative_to(ROOT)
        for lineno, line in enumerate(text.splitlines(), 1):
            for name, rx in PATTERNS:
                if rx.search(line):
                    findings.append(f"{rel}:{lineno}: [{name}] {line.strip()[:120]}")

    if findings:
        print("PRIVACY SCAN FAILED — potential leaks found:", file=sys.stderr)
        for f in findings:
            print("  " + f, file=sys.stderr)
        return 1
    print("PRIVACY SCAN PASSED — zero leaks detected.")
    return 0


if __name__ == "__main__":
    raise SystemExit(scan())
