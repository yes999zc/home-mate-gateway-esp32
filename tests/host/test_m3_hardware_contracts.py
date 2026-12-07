#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Host C++17 (-fno-exceptions -fno-rtti) & static contract tests for Milestone M3."""

from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent.parent

HARNESS_CPP = r"""
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "audio/pcm_spectrum.h"
#include "ui/display_interface.h"
#include "ui/five_screen_state.h"

namespace {

class DummyDisplay final : public hm::DisplayInterface {
public:
    void SetAssistantState(const std::string& state) override { last_state = state; }
    std::string last_state;
};

std::vector<int16_t> MakeSine(double freq_hz, uint32_t rate_hz, size_t samples, double amp) {
    std::vector<int16_t> out(samples, 0);
    constexpr double kPi = 3.14159265358979323846;
    for (size_t i = 0; i < samples; ++i) {
        const double v = amp * std::sin(2.0 * kPi * freq_hz * static_cast<double>(i) /
                                        static_cast<double>(rate_hz));
        out[i] = static_cast<int16_t>(std::lround(v));
    }
    return out;
}

}  // namespace

int main() {
    // 1. ComputePcmSpectrum8 edge & frequency-discrimination tests
    {
        const auto null_res = hm::ComputePcmSpectrum8(nullptr, 512, 16000);
        assert(null_res.overall_energy == 0);
        for (uint8_t b : null_res.bands) assert(b == 0);

        std::vector<int16_t> silence(512, 0);
        const auto zero_res = hm::ComputePcmSpectrum8(silence.data(), 0, 16000);
        assert(zero_res.overall_energy == 0);
        const auto sil_res = hm::ComputePcmSpectrum8(silence.data(), silence.size(), 16000);
        assert(sil_res.overall_energy == 0);
        for (uint8_t b : sil_res.bands) assert(b == 0);

        // Sub-noise-floor signal (amp=30 -> rms ~21 <= 64)
        const auto floor_noise = MakeSine(1000.0, 16000, 512, 30.0);
        const auto floor_res = hm::ComputePcmSpectrum8(floor_noise.data(), floor_noise.size(), 16000);
        assert(floor_res.overall_energy == 0);
        for (uint8_t b : floor_res.bands) assert(b == 0);

        // 250 Hz @ 16 kHz -> low bands [0..1] dominate high bands [5..7]
        const auto low_sine = MakeSine(250.0, 16000, 512, 8000.0);
        const auto low_res = hm::ComputePcmSpectrum8(low_sine.data(), low_sine.size(), 16000);
        const uint8_t low_peak = std::max(low_res.bands[0], low_res.bands[1]);
        const uint8_t high_max = std::max({low_res.bands[5], low_res.bands[6], low_res.bands[7]});
        assert(low_peak > high_max + 20);
        assert(low_res.overall_energy >= hm::XiaoRuiPersonaController::kMouthWideThreshold);

        // 1000 Hz @ 16 kHz -> exact bin k=8 -> band[3] peaks and drives mouth wide
        const auto mid_16k = MakeSine(1000.0, 16000, 512, 5000.0);
        const auto mid_16k_res = hm::ComputePcmSpectrum8(mid_16k.data(), mid_16k.size(), 16000);
        for (size_t i = 0; i < 8; ++i) {
            if (i != 3) {
                assert(mid_16k_res.bands[3] > mid_16k_res.bands[i]);
            }
        }
        assert(mid_16k_res.overall_energy >= hm::XiaoRuiPersonaController::kMouthWideThreshold);

        // 1000 Hz @ 24 kHz (480 samples) -> band[3] (1125 Hz) peaks
        const auto mid_24k = MakeSine(1000.0, 24000, 480, 6000.0);
        const auto mid_24k_res = hm::ComputePcmSpectrum8(mid_24k.data(), mid_24k.size(), 24000);
        assert(mid_24k_res.bands[3] >= mid_24k_res.bands[0]);
        assert(mid_24k_res.bands[3] > mid_24k_res.bands[7]);
        assert(mid_24k_res.overall_energy >= hm::XiaoRuiPersonaController::kMouthWideThreshold);

        // 3500 Hz @ 16 kHz -> exact bin k=28 -> band[6] dominates low bands
        const auto hi_16k = MakeSine(3500.0, 16000, 512, 7000.0);
        const auto hi_16k_res = hm::ComputePcmSpectrum8(hi_16k.data(), hi_16k.size(), 16000);
        for (size_t i = 0; i < 8; ++i) {
            if (i != 6) {
                assert(hi_16k_res.bands[6] > hi_16k_res.bands[i]);
            }
        }

        // INT16_MIN / INT16_MAX alternating square wave -> zero UB/overflow, <= 100
        std::vector<int16_t> extreme(256, 0);
        for (size_t i = 0; i < extreme.size(); ++i) {
            extreme[i] = (i % 2 == 0) ? std::numeric_limits<int16_t>::max()
                                      : std::numeric_limits<int16_t>::min();
        }
        const auto ext_res = hm::ComputePcmSpectrum8(extreme.data(), extreme.size(), 16000);
        assert(ext_res.overall_energy == 100);
        for (uint8_t b : ext_res.bands) assert(b <= 100);

        // Short slice (<128 samples) zero-padded safely
        const auto short_16k = MakeSine(1000.0, 16000, 40, 4000.0);
        const auto short_res = hm::ComputePcmSpectrum8(short_16k.data(), short_16k.size(), 16000);
        assert(short_res.overall_energy > 0 && short_res.overall_energy <= 100);
        for (uint8_t b : short_res.bands) assert(b <= 100);
    }

    // 2. DisplayInterface M3 compatibility & default telemetry checks
    {
        hm::DisplayTelemetry tel;
        assert(tel.free_psram_kb == 0);
        assert(!tel.camera_ready);
        assert(!tel.camera_flipped);
        assert(tel.brightness_pct == 60);

        DummyDisplay disp;
        disp.SetAssistantState("idle");
        assert(disp.last_state == "idle");
        const std::array<uint8_t, 8> bands{10, 20, 30, 40, 50, 60, 70, 80};
        disp.SetAudioLevels(bands, 42, false);
        disp.ShowShutterPreviewNotice("shutter");
        disp.ShowShutterPreview(nullptr, 0);
        disp.SetCameraState(true, false, "OV2640");
        disp.SetBacklightState(60, false);
        disp.SetActivePage(0);
        disp.SetVolumePct(65);
        disp.OnImuAccelSample(0, -1000, 0, true, 1234ULL);
        assert(!disp.ShouldLockAutoRotation());
        assert(!disp.WantsFastImuPolling());
        disp.SetRotationTimerPeriodMs(500);
        disp.SetOnTouchActivity([]() {});
        disp.SetOnPageChanged([](uint8_t) {});
        disp.SetOnCameraCapturePressed([]() {});
        disp.SetOnBrightnessCycle([]() {});
        disp.SetOnVolumeStep([](int) {});
        disp.SetOnCameraFlipToggled([](bool) {});
        disp.SetOnShakeDetected([]() {});
    }

    std::cout << "test_m3_hardware_contracts (C++17): PASSED\n";
    return 0;
}
"""


def read_text(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8")


def strip_cpp_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//.*", "", text)
    return text


def check_cpp_harness() -> None:
    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        src = tmp / "harness.cc"
        exe = tmp / "test_m3"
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
                "-I",
                str(ROOT / "main"),
                str(src),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


def check_kconfig_and_cmake() -> None:
    yml = read_text("main/idf_component.yml")
    assert "espressif/esp32-camera:" in yml
    assert "version: ~2.1.8" in yml
    assert '$CONFIG{HM_BOARD_CHD_BOX_LCD35} == True' in yml

    cmake = read_text("main/CMakeLists.txt")
    m = re.search(
        r"if\(CONFIG_HM_BOARD_CHD_BOX_LCD35\)(.*?)elseif\(CONFIG_HM_BOARD_XINGZHI_CUBE_154\)(.*?)endif\(\)",
        cmake,
        re.S,
    )
    assert m is not None, "Expected board conditional block in main/CMakeLists.txt"
    chd_block, other_blocks = m.group(1), m.group(2)
    assert '"board/chd_camera.cc"' in chd_block
    assert "esp32-camera" in chd_block
    assert "esp_driver_ledc" in chd_block
    assert "chd_camera.cc" not in other_blocks
    assert "esp32-camera" not in other_blocks

    chd_def = read_text("boards/chd-esp32s3-box-lcd35.defaults")
    required_lines = [
        "CONFIG_HM_BOARD_CHD_BOX_LCD35=y",
        "CONFIG_HM_UI_LANDSCAPE_35=y",
        "CONFIG_OV2640_SUPPORT=y",
        "CONFIG_OV3660_SUPPORT=y",
        "CONFIG_GC0308_SUPPORT=y",
        "CONFIG_OV7670_SUPPORT=n",
        "CONFIG_OV7725_SUPPORT=n",
        "CONFIG_NT99141_SUPPORT=n",
        "CONFIG_OV3640_SUPPORT=y",
        "CONFIG_OV5640_SUPPORT=y",
        "CONFIG_GC2145_SUPPORT=y",
        "CONFIG_GC032A_SUPPORT=y",
        "CONFIG_BF3005_SUPPORT=n",
        "CONFIG_BF20A6_SUPPORT=n",
        "CONFIG_SC101IOT_SUPPORT=n",
        "CONFIG_SC030IOT_SUPPORT=n",
        "CONFIG_SC031GS_SUPPORT=n",
        "CONFIG_HM1055_SUPPORT=n",
        "CONFIG_HM0360_SUPPORT=n",
        "CONFIG_MEGA_CCM_SUPPORT=n",
        "CONFIG_SCCB_HARDWARE_I2C_DRIVER_NEW=y",
        "CONFIG_SCCB_HARDWARE_I2C_DRIVER_LEGACY=n",
        "CONFIG_SCCB_HARDWARE_I2C_PORT1=y",
        "CONFIG_SCCB_HARDWARE_I2C_PORT0=n",
    ]
    def_lines = set(chd_def.splitlines())
    for req in required_lines:
        assert req in def_lines, f"Missing {req} in boards/chd-esp32s3-box-lcd35.defaults"

    for other in ("boards/xingzhi-cube-1.54tft.defaults", "boards/esp32s3-headless.defaults"):
        text = read_text(other)
        assert "CONFIG_HM_BOARD_CHD_BOX_LCD35=y" not in text


def check_hardware_and_concurrency_redlines() -> None:
    # 1. Zero legacy driver/i2c.h anywhere in main/ or optional_components/
    for base in (ROOT / "main", ROOT / "optional_components"):
        for p in base.rglob("*"):
            if p.suffix in (".h", ".hpp", ".c", ".cc", ".cpp"):
                txt = strip_cpp_comments(p.read_text(encoding="utf-8", errors="ignore"))
                assert not re.search(r'#\s*include\s*[<"]driver/i2c\.h[>"]', txt), (
                    f"Legacy driver/i2c.h forbidden in {p}"
                )
                assert not re.search(r"\blv_refr_now\s*\(", txt), f"lv_refr_now() forbidden in {p}"

    # 2. LEDC timer/channel isolation
    lcd_src = read_text("optional_components/hm_lvgl_ui/src/spi_lcd_panel.cc")
    assert "LEDC_TIMER_0" in lcd_src and "LEDC_CHANNEL_0" in lcd_src

    cfg_h = strip_cpp_comments(read_text("main/board/chd_box_config.h"))
    cam_h = strip_cpp_comments(read_text("main/board/chd_camera.h"))
    cam_cc = strip_cpp_comments(read_text("main/board/chd_camera.cc"))
    assert "LEDC_TIMER_2" in cfg_h and "LEDC_CHANNEL_1" in cfg_h
    assert "LEDC_TIMER_0" not in cfg_h and "LEDC_CHANNEL_0" not in cfg_h
    assert "LEDC_TIMER_0" not in cam_cc and "LEDC_CHANNEL_0" not in cam_cc

    # 3. Exact DVP pin constants & shared I2C1 config
    pin_checks = [
        "kCamPwdn = GPIO_NUM_NC",
        "kCamReset = GPIO_NUM_NC",
        "kCamXclk = GPIO_NUM_39",
        "kCamPclk = GPIO_NUM_14",
        "kCamVsync = GPIO_NUM_42",
        "kCamHref = GPIO_NUM_41",
        "kCamD0 = GPIO_NUM_12",
        "kCamD1 = GPIO_NUM_10",
        "kCamD2 = GPIO_NUM_9",
        "kCamD3 = GPIO_NUM_11",
        "kCamD4 = GPIO_NUM_13",
        "kCamD5 = GPIO_NUM_21",
        "kCamD6 = GPIO_NUM_38",
        "kCamD7 = GPIO_NUM_40",
        "kCamXclkFreqHz = 16000000",
        "kCamI2cPort = 1",
    ]
    for pc in pin_checks:
        assert pc in cfg_h, f"Missing pin constant {pc} in chd_box_config.h"
    assert "pin_sccb_sda = -1" in cam_cc
    assert "pin_sccb_scl = -1" in cam_cc
    assert "kCamI2cPort" in cam_cc
    assert "OV3660_PID" in cam_cc
    assert "PIXFORMAT_RGB565" in cam_cc
    assert "fmt2jpg" in cam_cc
    assert "esp_camera_fb_return" in cam_cc

    # 4. ChdCamera::Init strictly before imu_.Init(i2c_bus_) & protected pins untouched
    board_cc = strip_cpp_comments(read_text("main/board/chd_box_lcd35.cc"))
    init_cam_pos = board_cc.find("InitCamera()")
    init_imu_pos = board_cc.find("imu_.Init(i2c_bus_)")
    assert 0 < init_cam_pos < init_imu_pos, "InitCamera() must run strictly before imu_.Init()"
    assert "BUTTON_DOUBLE_CLICK" in board_cc
    assert "RawChargingPinActive()" in board_cc

    for p_text, name in (
        (cfg_h, "chd_box_config.h"),
        (cam_h, "chd_camera.h"),
        (cam_cc, "chd_camera.cc"),
        (board_cc, "chd_box_lcd35.cc"),
    ):
        for forbidden_gpio in ("GPIO_NUM_1", "GPIO_NUM_43", "GPIO_NUM_44"):
            assert not re.search(rf"\b{forbidden_gpio}\b", p_text), (
                f"{forbidden_gpio} must remain untouched in {name}"
            )

    # 5. No DisplayLockGuard inside power/audio/camera/board
    for rel in (
        "main/board/power_manager.h",
        "main/audio/audio_pipeline.h",
        "main/audio/audio_pipeline.cc",
        "main/board/chd_camera.h",
        "main/board/chd_camera.cc",
        "main/board/chd_box_lcd35.cc",
    ):
        assert "DisplayLockGuard" not in strip_cpp_comments(read_text(rel)), (
            f"DisplayLockGuard forbidden in {rel}"
        )

    # 6. Zero NVS writes in callbacks/timers/camera & zero photo persistence
    for rel, txt in (("chd_camera.h", cam_h), ("chd_camera.cc", cam_cc)):
        code = strip_cpp_comments(txt)
        for tok in ("nvs_set_", "nvs_commit", "nvs_erase", "fopen", "fwrite", "esp_vfs", "spiffs", "littlefs", "sdmmc"):
            assert tok not in code, f"{tok} forbidden in {rel}"

    main_code = strip_cpp_comments(read_text("main/main.cc"))
    for tok in ("fopen", "fwrite", "esp_vfs", "spiffs", "littlefs", "sdmmc"):
        assert tok not in main_code, f"{tok} forbidden in main.cc"

    # Extract PollImuRotation and InitBootButton from chd_box_lcd35.cc and ensure zero NVS writes
    poll_m = re.search(r"void PollImuRotation\(\)(.*?)void InitRotation\(", board_cc, re.S)
    assert poll_m is not None
    assert "nvs_set_" not in poll_m.group(1) and "nvs_commit" not in poll_m.group(1)

    btn_m = re.search(r"void InitBootButton\(\)(.*?)BoardCallbacks callbacks_;", board_cc, re.S)
    assert btn_m is not None
    assert "nvs_set_" not in btn_m.group(1) and "nvs_commit" not in btn_m.group(1)

    # 7. P1-1 shared I2C1 concurrency guards & contiguous PSRAM reservation
    touch_cc = strip_cpp_comments(read_text("optional_components/hm_lvgl_ui/src/touch_ft6336.cc"))
    codec_cc = strip_cpp_comments(read_text("main/board/box_audio_codec.cc"))
    init_rot_m = re.search(r"void InitRotation\(bool imu_ok\)(.*?)void InitAudio\(\)", board_cc, re.S)
    assert init_rot_m is not None
    assert "SharedI2c1AccessGuard" in init_rot_m.group(1), (
        "InitRotation must guard imu_.ReadAccelMg() with SharedI2c1AccessGuard"
    )
    assert "SharedI2c1PollGuard" in touch_cc and "SharedI2c1PollPauseGuard" in touch_cc
    assert "SharedI2c1PollGuard" in poll_m.group(1), "PollImuRotation must guard I2C1 with SharedI2c1PollGuard"
    assert "SharedI2c1AccessGuard" in codec_cc, "BoxAudioCodec must serialize I2C1 with SharedI2c1AccessGuard"
    assert "SharedI2c1PollPauseGuard" in codec_cc, (
        "BoxAudioCodec ctor/dtor must pause I2C1 polling during bus device registration"
    )
    assert "SharedI2c1PollPauseGuard" in cam_cc and "SharedI2c1AccessGuard" in cam_cc
    assert "AcquirePsramReserveLocked" in cam_cc and "heap_caps_get_largest_free_block" in cam_cc

    # 8. P2-1 UpdateLinkVisual() must not be called inside StartStaOrPortal (sys_evt callback)
    wifi_cb_m = re.search(r"wifi_\.StartStaOrPortal\s*\((.*?)\}\);\s*", main_code, re.S)
    assert wifi_cb_m is not None
    assert "UpdateLinkVisual(" not in wifi_cb_m.group(1), "UpdateLinkVisual() must not run in sys_evt callback"
    assert "RequestLinkVisualRefresh(" in wifi_cb_m.group(1)


def main() -> int:
    check_cpp_harness()
    check_kconfig_and_cmake()
    check_hardware_and_concurrency_redlines()
    print("test_m3_hardware_contracts: ALL PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
