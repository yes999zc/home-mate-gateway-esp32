#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Host C++17 (-fno-exceptions -fno-rtti) & static contract tests for Milestone M4."""

from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent.parent

HARNESS_CPP = r"""
#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "audio_levels_atomic.h"
#include "display_image_rgb565.h"
#include "ui/display_interface.h"
#include "xiaorui_asset_anchors.h"

namespace {

class MockDisplay final : public hm::DisplayInterface {
public:
    void SetAssistantState(const std::string& state) override { last_state = state; }
    std::string last_state;
};

}  // namespace

int main() {
    // 1. Anchor bounds vs screen dimensions
    static_assert(hm::ui_assets::kS1PoseWidth == 220 && hm::ui_assets::kS1PoseHeight == 276);
    static_assert(hm::ui_assets::kS1DiffOffsetX >= 0 &&
                  hm::ui_assets::kS1DiffOffsetX + hm::ui_assets::kS1DiffWidth <=
                      hm::ui_assets::kS1PoseWidth);
    static_assert(hm::ui_assets::kS1DiffOffsetY >= 0 &&
                  hm::ui_assets::kS1DiffOffsetY + hm::ui_assets::kS1DiffHeight <=
                      hm::ui_assets::kS1PoseHeight);

    static_assert(hm::ui_assets::kS2PoseWidth == 210 && hm::ui_assets::kS2PoseHeight == 250);
    static_assert(hm::ui_assets::kS2DiffOffsetX >= 0 &&
                  hm::ui_assets::kS2DiffOffsetX + hm::ui_assets::kS2DiffWidth <=
                      hm::ui_assets::kS2PoseWidth);
    static_assert(hm::ui_assets::kS2DiffOffsetY >= 0 &&
                  hm::ui_assets::kS2DiffOffsetY + hm::ui_assets::kS2DiffHeight <=
                      hm::ui_assets::kS2PoseHeight);

    static_assert(hm::ui_assets::kS5GameIconWidth == 44 && hm::ui_assets::kS5GameIconHeight == 44);

    // 2. Lock-free 8-band atomic audio packing/unpacking & clamping
    {
        hm::AudioLevelsAtomic mailbox;
        const std::array<uint8_t, 8> in{0, 12, 34, 56, 78, 99, 100, 250};
        mailbox.Store(in, 180, true);
        const auto out = mailbox.Load();
        assert(out.bands[0] == 0 && out.bands[1] == 12 && out.bands[5] == 99 &&
               out.bands[6] == 100 && out.bands[7] == 100);
        assert(out.overall_energy == 100);
        assert(out.from_playback);

        // Multi-thread concurrent writer/reader stress
        std::thread writer([&]() {
            for (int iter = 0; iter < 5000; ++iter) {
                const uint8_t v = static_cast<uint8_t>(iter % 101);
                std::array<uint8_t, 8> b{v, v, v, v, v, v, v, v};
                mailbox.Store(b, v, (iter & 1) != 0);
            }
        });
        for (int iter = 0; iter < 5000; ++iter) {
            const auto snap = mailbox.Load();
            assert(snap.overall_energy <= 100);
            for (uint8_t b : snap.bands) {
                assert(b <= 100);
            }
        }
        writer.join();
    }

    // 3. DisplayInterface::SetAssetResolver default no-op
    {
        MockDisplay disp;
        disp.SetAssetResolver([](const std::string&, const void**, size_t*) { return false; });
        disp.SetAssistantState("speaking");
        assert(disp.last_state == "speaking");
    }

    std::cout << "test_m4_lvgl_ui_contracts (C++17): PASSED\n";
    return 0;
}
"""


def read_text(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8")


def strip_cpp_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//.*", "", text)
    return text


def extract_cpp_function_body(text: str, sig_pattern: str) -> str:
    m = re.search(sig_pattern, text, re.S)
    assert m is not None, f"Could not find function matching {sig_pattern!r}"
    open_brace = text.find("{", m.end() - 1)
    assert open_brace != -1, f"Missing opening brace for {sig_pattern!r}"
    depth = 0
    in_str = False
    in_char = False
    escaped = False
    for idx in range(open_brace, len(text)):
        ch = text[idx]
        if escaped:
            escaped = False
            continue
        if ch == "\\" and (in_str or in_char):
            escaped = True
            continue
        if ch == '"' and not in_char:
            in_str = not in_str
            continue
        if ch == "'" and not in_str:
            in_char = not in_char
            continue
        if in_str or in_char:
            continue
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return text[open_brace + 1 : idx]
    raise AssertionError(f"Unbalanced braces for {sig_pattern!r}")


def png_dimensions(path: Path) -> tuple[int, int]:
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    assert data[12:16] == b"IHDR"
    return struct.unpack(">II", data[16:24])


def check_cpp_harness() -> None:
    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        src = tmp / "harness.cc"
        exe = tmp / "test_m4"
        src.write_text(HARNESS_CPP, encoding="utf-8")
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-O2",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fno-exceptions",
                "-fno-rtti",
                "-pthread",
                "-I",
                str(ROOT / "main"),
                "-I",
                str(ROOT / "optional_components" / "hm_lvgl_ui" / "include"),
                str(src),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


def check_assets_and_anchors() -> None:
    anchors = read_text("optional_components/hm_lvgl_ui/include/xiaorui_asset_anchors.h")
    assert "kS1PoseWidth = 220" in anchors
    assert "kS1PoseHeight = 276" in anchors
    assert "kS2PoseWidth = 210" in anchors
    assert "kS2PoseHeight = 250" in anchors

    ui_dir = ROOT / "optional_components" / "hm_lvgl_ui" / "assets" / "ui"
    for pose in ("idle", "speak", "music_think", "sleep"):
        assert png_dimensions(ui_dir / f"s1_pose_{pose}.png") == (220, 276)
        assert png_dimensions(ui_dir / f"s2_pose_{pose}.png") == (210, 250)
    for diff in ("blink", "listen", "mouth_mid", "mouth_wide", "blush", "dizzy", "wink"):
        assert png_dimensions(ui_dir / f"s1_diff_{diff}.png") == (74, 52)
    for diff in ("blink", "mouth_mid", "mouth_wide", "wink"):
        assert png_dimensions(ui_dir / f"s2_diff_{diff}.png") == (70, 50)
    assert png_dimensions(ui_dir / "s5_game_icon.png") == (44, 44)


def check_cmake_and_fonts() -> None:
    cmake = read_text("optional_components/hm_lvgl_ui/CMakeLists.txt")
    m = re.search(
        r"if\(CONFIG_HM_UI_LANDSCAPE_35\)(.*?)elseif\(CONFIG_HM_UI_COMPACT\)(.*?)endif\(\)",
        cmake,
        re.S,
    )
    assert m is not None, "Expected CONFIG_HM_UI_LANDSCAPE_35 / CONFIG_HM_UI_COMPACT gating"
    chd_block, compact_block = m.group(1), m.group(2)

    expected_views = [
        "src/phase_b_display.cc",
        "src/views/view_anime_theater.cc",
        "src/views/view_anime_pop.cc",
        "src/views/view_paper_clock.cc",
        "src/views/view_cyber_deck.cc",
        "src/views/view_arcade_lab.cc",
    ]
    for v in expected_views:
        assert v in chd_block, f"Missing {v} in CONFIG_HM_UI_LANDSCAPE_35 block"
        assert v not in compact_block, f"{v} leaked into CONFIG_HM_UI_COMPACT block"

    expected_assets = [
        "assets/ui/s1_bg.jpg",
        "assets/ui/s2_bg.jpg",
        "assets/ui/s1_pose_idle.png",
        "assets/ui/s1_pose_speak.png",
        "assets/ui/s1_pose_music_think.png",
        "assets/ui/s1_pose_sleep.png",
        "assets/ui/s1_diff_blink.png",
        "assets/ui/s1_diff_listen.png",
        "assets/ui/s1_diff_mouth_mid.png",
        "assets/ui/s1_diff_mouth_wide.png",
        "assets/ui/s1_diff_blush.png",
        "assets/ui/s1_diff_dizzy.png",
        "assets/ui/s1_diff_wink.png",
        "assets/ui/s2_pose_idle.png",
        "assets/ui/s2_pose_speak.png",
        "assets/ui/s2_pose_music_think.png",
        "assets/ui/s2_pose_sleep.png",
        "assets/ui/s2_diff_blink.png",
        "assets/ui/s2_diff_mouth_mid.png",
        "assets/ui/s2_diff_mouth_wide.png",
        "assets/ui/s2_diff_wink.png",
        "assets/ui/s5_game_icon.png",
    ]
    assert len(expected_assets) == 22
    for asset in expected_assets:
        assert asset in chd_block, f"Missing {asset} in CONFIG_HM_UI_LANDSCAPE_35 block"
        assert asset not in compact_block, f"{asset} leaked into CONFIG_HM_UI_COMPACT block"

    assert "src/compact_display.cc" in compact_block
    assert "src/compact_display.cc" not in chd_block

    chd_def = set(read_text("boards/chd-esp32s3-box-lcd35.defaults").splitlines())
    for k in (
        "CONFIG_LV_FONT_MONTSERRAT_14=y",
        "CONFIG_LV_FONT_MONTSERRAT_20=y",
        "CONFIG_LV_FONT_MONTSERRAT_28=y",
        "CONFIG_LV_FONT_MONTSERRAT_48=y",
    ):
        assert k in chd_def, f"Missing {k} in boards/chd-esp32s3-box-lcd35.defaults"


def check_redlines_and_psram() -> None:
    ui_root = ROOT / "optional_components" / "hm_lvgl_ui"
    for p in ui_root.rglob("*"):
        if p.suffix in (".h", ".hpp", ".c", ".cc", ".cpp"):
            code = strip_cpp_comments(p.read_text(encoding="utf-8", errors="ignore"))
            assert not re.search(r"\blv_refr_now\s*\(", code), f"lv_refr_now forbidden in {p}"
            assert not re.search(r'#\s*include\s*[<"]driver/i2c\.h[>"]', code), (
                f"Legacy driver/i2c.h forbidden in {p}"
            )
            assert "esp_timer_create" not in code, f"esp_timer_create unexpected in {p}"
            for tok in ("nvs_set_", "nvs_commit", "nvs_erase", "fopen", "fwrite"):
                assert tok not in code, f"{tok} forbidden in {p}"

    phase_b_cc = strip_cpp_comments(
        read_text("optional_components/hm_lvgl_ui/src/phase_b_display.cc")
    )
    # SetAudioLevels MUST be lock-free (no DisplayLockGuard inside its body)
    m_audio = re.search(r"void PhaseBDisplay::SetAudioLevels\([^)]*\)\s*\{(.*?)\}", phase_b_cc, re.S)
    assert m_audio is not None
    assert "DisplayLockGuard" not in m_audio.group(1)
    assert "audio_atomics_.Store" in m_audio.group(1)

    assert "fallback = &lv_font_montserrat_14" in phase_b_cc
    assert "lv_timer_set_period" in phase_b_cc
    assert "heap_caps_free" in phase_b_cc
    assert "lv_image_cache_drop" in phase_b_cc
    assert "lv_image_set_src(preview_img_, nullptr)" in phase_b_cc

    view_h = strip_cpp_comments(read_text("optional_components/hm_lvgl_ui/include/phase_b_view.h"))
    assert "heap_caps_free" in view_h
    assert "lv_image_cache_drop" in view_h
    assert "lv_image_set_src(img_obj, nullptr)" in view_h

    main_cc = strip_cpp_comments(read_text("main/main.cc"))
    assert "SetAssetResolver" in main_cc
    assert "assets_.GetAsset" in main_cc


def check_phase_b_page_switch_and_defensive_contracts() -> None:
    phase_b_h = strip_cpp_comments(
        read_text("optional_components/hm_lvgl_ui/include/phase_b_display.h")
    )
    assert re.search(r"\bFiveScreenPage\s+rendered_page_\b", phase_b_h), (
        "PhaseBDisplay must track rendered_page_ separately from nav_.page()"
    )
    assert re.search(r"\buint64_t\s+init_ms_\b", phase_b_h), (
        "PhaseBDisplay must track init_ms_ for UiTickCb fallback delay"
    )

    phase_b_cc = strip_cpp_comments(
        read_text("optional_components/hm_lvgl_ui/src/phase_b_display.cc")
    )

    # 1. SetActivePage MUST NOT pre-mutate nav_.RestoreFromNvs before SwitchToPageLocked
    set_page_body = extract_cpp_function_body(
        phase_b_cc, r"void\s+PhaseBDisplay::SetActivePage\([^)]*\)\s*\{"
    )
    assert "RestoreFromNvs" not in set_page_body, (
        "SetActivePage must not pre-mutate nav_.RestoreFromNvs before SwitchToPageLocked"
    )
    assert "SanitizeFiveScreenPage" in set_page_body
    assert re.search(r"SwitchToPageLocked\s*\(\s*target\s*,\s*false\s*\)", set_page_body), (
        "SetActivePage must delegate sanitized target to SwitchToPageLocked(target, false)"
    )

    # 2. SwitchToPageLocked checks rendered_page_ == target (not nav_.page() == target)
    switch_body = extract_cpp_function_body(
        phase_b_cc, r"void\s+PhaseBDisplay::SwitchToPageLocked\([^)]*\)\s*\{"
    )
    assert "rendered_page_ == target" in switch_body, (
        "SwitchToPageLocked same_page check must compare rendered_page_ == target"
    )
    assert "nav_.page() == target" not in switch_body, (
        "SwitchToPageLocked must not compare nav_.page() == target for same_page"
    )
    assert "rendered_page_ = target" in switch_body
    assert "RestoreFromNvs" in switch_body

    # 3. BuildUiLocked records init_ms_ and UiTickCb waits >= 1000 ms before auto-building page 0
    build_body = extract_cpp_function_body(
        phase_b_cc, r"void\s+PhaseBDisplay::BuildUiLocked\([^)]*\)\s*\{"
    )
    assert re.search(r"init_ms_\s*=\s*NowMs\s*\(\s*\)", build_body), (
        "BuildUiLocked must initialize init_ms_ = NowMs()"
    )

    tick_body = extract_cpp_function_body(
        phase_b_cc, r"void\s+PhaseBDisplay::UiTickCb\([^)]*\)\s*\{"
    )
    m_auto = re.search(
        r"if\s*\((.*?)\)\s*\{\s*self->SwitchToPageLocked\([^;]+\);\s*\}",
        tick_body,
        re.S,
    )
    assert m_auto is not None, "Expected !initial_view_built_ guard around SwitchToPageLocked in UiTickCb"
    assert "initial_view_built_" in m_auto.group(1)
    assert "init_ms_" in m_auto.group(1) and "1000" in m_auto.group(1), (
        "UiTickCb must delay auto-build by >= 1000 ms after init_ms_ so SetActivePage runs first"
    )

    # 4. ShowMediaBufferLocked null-checks preview_img_ & preview_overlay_
    media_body = extract_cpp_function_body(
        phase_b_cc, r"(?:bool|void)\s+PhaseBDisplay::ShowMediaBufferLocked\([^)]*\)\s*\{"
    )
    assert "preview_img_ == nullptr" in media_body
    assert "preview_overlay_ == nullptr" in media_body
    assert "heap_caps_free(buf)" in media_body

    # 5. OnImuAccelSample gates active_view_->OnImuSample on !media_active_
    imu_body = extract_cpp_function_body(
        phase_b_cc, r"void\s+PhaseBDisplay::OnImuAccelSample\([^)]*\)\s*\{"
    )
    assert re.search(
        r"if\s*\(\s*active_view_\s*&&\s*!media_active_\s*\)\s*\{\s*active_view_->OnImuSample",
        imu_body,
        re.S,
    ), "OnImuAccelSample must gate active_view_->OnImuSample on !media_active_"


def main() -> int:
    check_cpp_harness()
    check_assets_and_anchors()
    check_cmake_and_fonts()
    check_redlines_and_psram()
    check_phase_b_page_switch_and_defensive_contracts()
    print("test_m4_lvgl_ui_contracts: ALL PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
