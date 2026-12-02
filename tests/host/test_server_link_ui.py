#!/usr/bin/env python3
"""Host C++ unit test for 3-state ServerLinkVisual UI mapping."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent.parent

HARNESS_CPP = r"""
#include <cassert>
#include <cstring>
#include <iostream>

#include "ui/server_link_ui.h"

int main() {
    using hm::ServerLinkVisual;
    assert(hm::ResolveServerLinkVisual(true, true, true) == ServerLinkVisual::kOnline);
    assert(hm::ResolveServerLinkVisual(true, false, true) == ServerLinkVisual::kStandby);
    assert(hm::ResolveServerLinkVisual(true, false, false) == ServerLinkVisual::kOffline);
    assert(hm::ResolveServerLinkVisual(false, false, true) == ServerLinkVisual::kOffline);

    assert(std::strcmp(hm::ServerLinkText(ServerLinkVisual::kOnline), "在线") == 0);
    assert(std::strcmp(hm::ServerLinkText(ServerLinkVisual::kStandby), "待机") == 0);
    assert(std::strcmp(hm::ServerLinkText(ServerLinkVisual::kOffline), "离线") == 0);

    assert(hm::ServerLinkDotBreathing(ServerLinkVisual::kOnline));
    assert(!hm::ServerLinkDotBreathing(ServerLinkVisual::kStandby));
    assert(!hm::ServerLinkDotBreathing(ServerLinkVisual::kOffline));

    assert(hm::ServerLinkAvatarOpacity(ServerLinkVisual::kOnline, false) == 255);
    assert(hm::ServerLinkAvatarOpacity(ServerLinkVisual::kOnline, true) == 77);
    assert(hm::ServerLinkAvatarOpacity(ServerLinkVisual::kStandby, false) == 204);
    assert(hm::ServerLinkAvatarOpacity(ServerLinkVisual::kOffline, false) == 102);

    std::cout << "test_server_link_ui: ALL PASSED\n";
    return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory() as tmp:
        harness = Path(tmp) / "harness.cc"
        harness.write_text(HARNESS_CPP, encoding="utf-8")
        binary = Path(tmp) / "test_link"
        subprocess.run([
            "c++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
            "-I", str(ROOT / "main"),
            str(harness),
            "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
