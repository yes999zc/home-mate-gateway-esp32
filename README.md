# Home Mate ESP32 Device Gateway

[![Website](https://img.shields.io/badge/Website-harness.fan-1f6b45?style=flat-square)](https://harness.fan)
[![Release](https://img.shields.io/badge/Release-v0.2.0-2563EB?style=flat-square)](https://github.com/yes999zc/home-mate-gateway-esp32/releases/tag/v0.2.0)
[![License: AGPL-3.0-only](https://img.shields.io/badge/License-AGPL%203.0-blue.svg)](LICENSE)
[![Protocol: Apache-2.0](https://img.shields.io/badge/Protocol-Apache%202.0-green.svg)](LICENSE-PROTOCOL-APACHE-2.0)

[简体中文](README.zh-CN.md) · **English** · [Official Website (harness.fan)](https://harness.fan)

Clean, standalone **ESP-IDF 6.1** device gateway connecting ESP32-S3 voice & smart-display terminals natively to **`hm-core` (`v0.7.0+`)** over **Home Mate Northbound Protocol v2** (TCP `:8932` NDJSON + UDP `:8933` LAN discovery).

Built from scratch with minimal official ESP-IDF components (zero `xiaozhi-esp32` fork baggage, zero Opus/WebSocket/MQTT bloat).

---

## Unified 4-Repository Home Mate Ecosystem

| Repository | Latest | Role |
| :--- | :--- | :--- |
| **[`yes999zc/home-mate`](https://github.com/yes999zc/home-mate)** | [`v0.7.0`](https://github.com/yes999zc/home-mate/releases/tag/v0.7.0) | Sovereign Edge Brain (`hm-core`) + Vue 3 Web Console (`DisplayImage` & Camera/Vision LLM pipeline) + WakeNet9 admission + Master Brain Agent |
| **[`yes999zc/home-mate-gateway-linux`](https://github.com/yes999zc/home-mate-gateway-linux)** | [`v0.3.2`](https://github.com/yes999zc/home-mate-gateway-linux/releases/tag/v0.3.2) | Unified Rust Linux speaker gateway (Echo Dot 2 & Xiaomi LX06 256 MB / 128 MB, prebuilt KWS, 2 MiB log cap & STFT-ERB RES) |
| **`yes999zc/home-mate-gateway-esp32`** *(this repo)* | [`v0.2.0`](https://github.com/yes999zc/home-mate-gateway-esp32/releases/tag/v0.2.0) | Clean ESP-IDF 6.1 multi-board ESP32-S3 gateway (CHD 3.5" 5-screen XiaoRui UI + DVP Camera + Weather + Full-Duplex S2S, CubeBox 1.54", Headless) |
| **[`yes999zc/home-mate-gateway-android`](https://github.com/yes999zc/home-mate-gateway-android)** | [`v2.6.3`](https://github.com/yes999zc/home-mate-gateway-android/releases/tag/v2.6.3) | Universal adaptive Android APK for smart displays, 86 panels, tablets, phones & Phicomm R1 (with **Xiao Rui Desktop Pet** & **R1 Installer**) |

---

## Before You Start (Hardware Minimums & Built-In Wi-Fi Setup)

1. **Hardware Minimum**: Board MUST be **ESP32-S3 with 16 MB QIO Flash + 8 MB OPI (Octal) PSRAM** (`sdkconfig.defaults` and partition tables require 16 MB Flash and Octal PSRAM; standard 4 MB / 8 MB Flash boards will boot-loop).
2. **USB-C Data Cable & Driver**: Use a **USB-C data cable** (not charge-only). On Windows, if no `COMx` port appears in Device Manager, install the CH340 or CP2102 USB-Serial driver.
3. **LAN Core Prerequisite**: Run `hm-core v0.7.0+` on a LAN NAS/PC (`HM_GATEWAY_ALLOW_LAN=1`, ports `8932/tcp` & `8933/udp` open), or on a standalone Android Core with Allow-LAN enabled.
4. **Built-In SoftAP Wi-Fi Provisioning (Fresh Boards)**: On first boot without saved Wi-Fi, the board opens hotspot **`HomeMate-Setup-XXXX`**. Join it on your phone and browse **`http://192.168.4.1/`** to enter your **2.4 GHz Wi-Fi**, Core IP (optional — auto-discovered via UDP), and Bearer token.
5. **Default Wake Word Note**: ESP32-S3 runs Espressif WakeNet9 with default wake word **`你好小智`** (unlike `你好小瑞` on Android/Linux; see [Core README Section 3.9](https://github.com/yes999zc/home-mate/blob/main/README.md#39-first-time-console-setup-llm-asr-tts-s2s-full-duplex--wake-word) for Core LLM/ASR/TTS setup).

---

## Supported Boards & 3-Tier Adaptive Display

One repository, one protocol & audio state machine, selected via `-DSDKCONFIG_DEFAULTS`:

| Board Profile | Display Tier | Hardware Highlights | Duplex / AEC |
| :--- | :--- | :--- | :--- |
| **`chd-esp32s3-box-lcd35`** | `CONFIG_HM_UI_LANDSCAPE_35` (480×320 5-Screen XiaoRui LVGL 9 UI: Persona + Weather + Clock + Audio/Volume + TiltStar IMU Game + `DisplayImage`) | ST7796 3.5" SPI3, hardware-calibrated FT6336 touch (80 Hz poll), DVP Camera (`camera_capture`/`camera_frame`), ICM-42607 IMU, ES8311 DAC + ES7210 TDM (`MIC1` + `MIC3` HW ref) | **`full`** / `aec.owner="device"` |
| **`xingzhi-cube-1.54tft`** | `CONFIG_HM_UI_COMPACT` (240×240 Companion Screen + `DisplayImage`) | ST7789 1.54" SPI3 80 MHz Mode 3, Simplex I2S (I2S0 TX 24 kHz + I2S1 RX 16 kHz), 3 physical buttons (`BOOT`/`VOL+`/`VOL-`), RTC `GPIO21` power latch | **`half`** / `aec.owner="none"` |
| **`esp32s3-headless`** | `CONFIG_HM_UI_NONE` (**Zero LVGL** — excluded at CMake configure time) | Kconfig-configurable Simplex I2S pins, BOOT button, optional WS2812/GPIO status LED mapped to `AssistantState` | **`half`** / `aec.owner="none"` |

---

## Key Capabilities

- **Native `hm-core v0.7.0+` Integration**: UDP `:8933` LAN auto-discovery (source-IP pinned, private-LAN validated), TCP `:8932` NDJSON (`TCP_NODELAY`, 32 KiB steady PSRAM RX buffer dynamically expanding to 768 KiB for `DisplayImage` and shrinking back, 45 s `echo_health` keepalive, RTT/2 clock sync with `WallClockSync::Reset()`, periodic Core `time_set`, multi-device arbitration fields, and exponential Wi-Fi reconnect backoff), native WakeNet9 keyword admission with ASR slicing, plus OTA rollback confirmation (`esp_ota_mark_app_valid_cancel_rollback`).
- **5-Screen XiaoRui UI, DVP Camera & Weather (CHD 3.5")**: Five swipeable screens with 13 vector icons (zero emoji), dual-path real-time weather (local Open-Meteo fallback + Core `weather_set`), DVP camera capture (`"camera"` capability + `camera_capture`/`camera_frame` for Core VLM `camera_look`), Screen 4 `0–100%` volume controls (boot default `65`) + live spectrum, and Screen 5 TiltStar IMU game.
- **Fixed-Clock Full-Duplex Audio & Resampling**: CHD I2S0 stays fixed at 24 kHz full-duplex (zero runtime clock reconfig, boot default volume `65`, adjustable `0–100`); `PlaybackResampler` resamples incoming `16 / 22.05 / 24 / 44.1 / 48 kHz` audio smoothly to `24 kHz`.
- **Full-Duplex S2S Realtime Voice (`DuplexEchoGate`)**: Boots in everyday `half` duplex (never self-interrupts on non-keyword speech). Upon `ModeSet("full")`, replies `ModeReport` within 3 s and runs hardware-referenced ESP-SR AFE + pure C++ `DuplexEchoGate` (onset guard, AEC health fail-closed, optional 2-block/160 ms double-talk confirm + 160 ms local pre-roll).
- **Screen-Cast Preview (`DisplayImage` / `DismissImage`)**: Capability-gated `"display_image"` frame for PNG and Baseline JPEG (`SOF0`) (`24 B..512 KiB`, `<= 480×320`, rejects Progressive `SOF2` and decompression bombs) with tap-to-dismiss, one-shot `duration_ms` auto-dismiss, and immediate PSRAM release.
- **Hardware Hardening Preserved**: FT6336 `transaction_timeout_ms = 50`, 5 s touch & IMU error backoff, bus-hang-only atomic shared I2C1 reset, zero runtime `ESP_ERROR_CHECK` in `BoxAudioCodec`, inline IO0 3 s factory reset (never `SystemReset`), zero `lv_refr_now` in callbacks, zero `DisplayLockGuard` in `esp_timer`.

---

## Build & Host Verification

### 1. Run Pure C++ Host Tests (Zero Hardware Required)

```bash
for t in tests/host/test_*.py; do python3 "$t"; done
python3 tools/gen_xiaorui_assets.py --verify
python3 tools/gen_ui_icons.py --verify
python3 tools/privacy_scan.py
```

### 2. Build Firmware with ESP-IDF 6.1

```bash
# CHD-ESP32-S3-BOX 3.5" Landscape (Full-Duplex S2S + 5-Screen UI + DVP Camera)
idf.py -B build-chd -DSDKCONFIG=build-chd/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;boards/chd-esp32s3-box-lcd35.defaults" set-target esp32s3 build

# Xingzhi Cube 1.54" 240x240 (CubeBox, Half-Duplex)
idf.py -B build-cube -DSDKCONFIG=build-cube/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;boards/xingzhi-cube-1.54tft.defaults" set-target esp32s3 build

# Generic Headless ESP32-S3 (Zero LVGL)
idf.py -B build-headless -DSDKCONFIG=build-headless/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;boards/esp32s3-headless.defaults" set-target esp32s3 build
```

### 3. Flash Prebuilt Firmware (`v0.2.0`, Recommended — Zero Compile)

#### Option A: One-Click Browser Web Flasher (Zero CLI, Chrome / Edge)

Plug your ESP32-S3 board into USB-C and open the official same-origin WebSerial flasher — no Python, no `esptool`, no command line required:

- **English**: **[https://harness.fan/en/flash/](https://harness.fan/en/flash/)**
- **简体中文**: **[https://harness.fan/flash/](https://harness.fan/flash/)**

Select your board (`chd-lcd35`, `cube-1.54tft`, or `headless`) and click **Connect & Flash**. It writes only the 4 safe boot/app partitions (`0x0`, `0x8000`, `0xd000`, `0x20000`) and preserves existing Wi-Fi NVS (`0x9000`) and `assets` (`0x800000`).

#### Option B: Offline CLI Flash (`esptool.py`)

Download and extract the matching board archive + `SHA256SUMS.txt` from **[Releases (`v0.2.0`)](https://github.com/yes999zc/home-mate-gateway-esp32/releases/tag/v0.2.0)**. Always use `@flash_args` so your Wi-Fi NVS (`0x9000`) and optional `assets` partition (`0x800000`) stay preserved:

```bash
# Install esptool once (requires Python 3)
pip install esptool

# Windows (replace COM3 with your Device Manager port; hold BOOT + tap RST if flashing fails to sync)
esptool.py --chip esp32s3 -p COM3 write_flash @flash_args

# macOS / Linux
esptool.py --chip esp32s3 -p /dev/cu.usbmodem* write_flash @flash_args
```

After reboot:
- Boards previously running `xiaozhi-esp32` keep their Wi-Fi credentials and `0x800000` font/WakeNet9 assets automatically;
- Fresh boards open Wi-Fi hotspot **`HomeMate-Setup-XXXX`** — join on your phone and open **`http://192.168.4.1/`** to configure Wi-Fi & Core IP, then test with **`你好小智`**.

### 4. About `assets.bin` (`0x800000` Font & WakeNet9 Partition)

If your board already ran stock `xiaozhi-esp32`, `0x800000` already holds Chinese fonts and WakeNet9 models and `@flash_args` preserves it intact. For a brand-new blank flash display board, pack `srmodels.bin` (from `build-chd/srmodels/srmodels.bin`) and a Chinese font `.bin` into `assets.bin` and flash it at `0x800000`:

```bash
python3 assets/build_assets.py -o assets.bin \
  --font path/to/font_noto_sans_common_20_4.bin \
  --srmodels path/to/srmodels.bin
esptool.py --chip esp32s3 -p <PORT> write_flash 0x800000 assets.bin
```

---

## Copy-Paste AI Coding Agent Quickstart

```text
Help me flash and pair my ESP32-S3 device (16 MB Flash + 8 MB OPI PSRAM; CHD 3.5" / Xingzhi Cube 1.54" / Headless) from https://github.com/yes999zc/home-mate-gateway-esp32 (`v0.2.0`) to my Home Mate Core `v0.7.0` at <CORE_IP>:
1. Verify `http://<CORE_IP>:8930/api/v0/status` reports `hm-core v0.7.0+` with `HM_GATEWAY_ALLOW_LAN=1` (`:8932` & UDP `:8933`).
2. Download the matching board firmware bundle from Release `v0.2.0` (verify `SHA256SUMS.txt`) or build with ESP-IDF 6.1 and run the pure C++ host tests (`for t in tests/host/test_*.py; do python3 "$t"; done` + `python3 tools/privacy_scan.py`).
3. Install `esptool`, identify my serial port (`COMx` on Windows, `/dev/cu.usbmodem*` on macOS), and flash with `esptool.py --chip esp32s3 -p <PORT> write_flash @flash_args` (never erasing `0x9000` NVS or `0x800000` assets).
4. For a fresh board, guide me through `HomeMate-Setup-XXXX` -> `http://192.168.4.1/`; confirm `:8932` connection, default WakeNet9 wake word (`你好小智`), `DisplayImage` push, and (on CHD 3.5") 5-screen UI + camera capture from the Web Console.
```

---

## Licensing

Dual-licensed following the Home Mate ecosystem convention:
- Gateway firmware: **`AGPL-3.0-only`** ([`LICENSE`](LICENSE))
- Northbound v2 protocol codec & tests: **`Apache-2.0`** ([`LICENSE-PROTOCOL-APACHE-2.0`](LICENSE-PROTOCOL-APACHE-2.0))

See [`LICENSING.md`](LICENSING.md) for details.
