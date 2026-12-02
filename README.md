# Home Mate ESP32 Device Gateway

[![Website](https://img.shields.io/badge/Website-mymate.homes-1f6b45?style=flat-square)](https://mymate.homes)
[![Release](https://img.shields.io/badge/Release-v0.1.1-2563EB?style=flat-square)](https://github.com/yes999zc/home-mate-gateway-esp32/releases/tag/v0.1.1)
[![License: AGPL-3.0-only](https://img.shields.io/badge/License-AGPL%203.0-blue.svg)](LICENSE)
[![Protocol: Apache-2.0](https://img.shields.io/badge/Protocol-Apache%202.0-green.svg)](LICENSE-PROTOCOL-APACHE-2.0)

[简体中文](README.zh-CN.md) · **English** · [Official Website (mymate.homes)](https://mymate.homes)

Clean, standalone **ESP-IDF 6.1** device gateway connecting ESP32-S3 voice & smart-display terminals natively to **`hm-core` (`v0.5.1+`)** over **Home Mate Northbound Protocol v2** (TCP `:8932` NDJSON + UDP `:8933` LAN discovery).

Built from scratch with minimal official ESP-IDF components (zero `xiaozhi-esp32` fork baggage, zero Opus/WebSocket/MQTT/camera bloat).

---

## Unified 4-Repository Home Mate Ecosystem

| Repository | Latest | Role |
| :--- | :--- | :--- |
| **[`yes999zc/home-mate`](https://github.com/yes999zc/home-mate)** | [`v0.5.1`](https://github.com/yes999zc/home-mate/releases/tag/v0.5.1) | Sovereign Edge Brain (`hm-core`) + Vue 3 Web Console (`DisplayImage` push card) + WakeNet9 admission + Master Brain Agent |
| **[`yes999zc/home-mate-gateway-linux`](https://github.com/yes999zc/home-mate-gateway-linux)** | [`v0.2.1`](https://github.com/yes999zc/home-mate-gateway-linux/releases/tag/v0.2.1) | Unified Rust Linux speaker gateway (Echo Dot 2 & Xiaomi LX06 256 MB / 128 MB, music-wake fixes & STFT-ERB RES) |
| **`yes999zc/home-mate-gateway-esp32`** *(this repo)* | [`v0.1.1`](https://github.com/yes999zc/home-mate-gateway-esp32/releases/tag/v0.1.1) | Clean ESP-IDF 6.1 multi-board ESP32-S3 gateway (CHD 3.5" paper-and-ink Full-Duplex S2S + `DisplayImage`, CubeBox 1.54", Headless) |
| **[`yes999zc/home-mate-gateway-android`](https://github.com/yes999zc/home-mate-gateway-android)** | [`v2.5.0`](https://github.com/yes999zc/home-mate-gateway-android/releases/tag/v2.5.0) | Universal adaptive Android APK for smart displays, 86 panels, tablets & phones (with **Xiao Rui Desktop Pet**) |

---

## Supported Boards & 3-Tier Adaptive Display

One repository, one protocol & audio state machine, selected via `-DSDKCONFIG_DEFAULTS`:

| Board Profile | Display Tier | Hardware Highlights | Duplex / AEC |
| :--- | :--- | :--- | :--- |
| **`chd-esp32s3-box-lcd35`** | `CONFIG_HM_UI_LANDSCAPE_35` (480×320 Paper-and-Ink Persona Phase B A/B/C/D + Dino + Subtitle + `DisplayImage`) | ST7796 3.5" SPI3, FT6336 hardened touch, ICM-42607 0°/180° auto-rotation, ES8311 DAC + ES7210 TDM (`MIC1` + `MIC3` HW ref) | **`full`** / `aec.owner="device"` |
| **`xingzhi-cube-1.54tft`** | `CONFIG_HM_UI_COMPACT` (240×240 Companion Screen + `DisplayImage`) | ST7789 1.54" SPI3 80 MHz Mode 3, Simplex I2S (I2S0 TX 24 kHz + I2S1 RX 16 kHz), 3 physical buttons (`BOOT`/`VOL+`/`VOL-`), RTC `GPIO21` power latch | **`half`** / `aec.owner="none"` |
| **`esp32s3-headless`** | `CONFIG_HM_UI_NONE` (**Zero LVGL** — excluded at CMake configure time) | Kconfig-configurable Simplex I2S pins, BOOT button, optional WS2812/GPIO status LED mapped to `AssistantState` | **`half`** / `aec.owner="none"` |

---

## Key Capabilities

- **Native `hm-core v0.5.1+` Integration**: UDP `:8933` LAN auto-discovery (source-IP pinned, private-LAN validated), TCP `:8932` NDJSON (`TCP_NODELAY`, 32 KiB steady PSRAM RX buffer dynamically expanding to 768 KiB for `DisplayImage` and shrinking back, 45 s `echo_health` keepalive), and native WakeNet9 keyword admission with ASR slicing.
- **Fixed-Clock Full-Duplex Audio & Resampling**: CHD I2S0 stays fixed at 24 kHz full-duplex (zero runtime clock reconfig, volume capped ≤ 65 to prevent PA clipping); `PlaybackResampler` resamples incoming `16 / 22.05 / 24 / 44.1 / 48 kHz` audio smoothly to `24 kHz`.
- **Full-Duplex S2S Realtime Voice (`DuplexEchoGate`)**: Boots in everyday `half` duplex (never self-interrupts on non-keyword speech). Upon `ModeSet("full")`, replies `ModeReport` within 3 s and runs hardware-referenced ESP-SR AFE + pure C++ `DuplexEchoGate` (onset guard, AEC health fail-closed, optional 2-block/160 ms double-talk confirm + 160 ms local pre-roll).
- **Screen-Cast Preview (`DisplayImage` / `DismissImage`)**: Capability-gated `"display_image"` frame for PNG and Baseline JPEG (`SOF0`) (`24 B..512 KiB`, `<= 480×320`, rejects Progressive `SOF2` and decompression bombs) with tap-to-dismiss, one-shot `duration_ms` auto-dismiss, and immediate PSRAM release.
- **Hardware Hardening Preserved**: FT6336 `transaction_timeout_ms = 50`, 5 s touch & IMU error backoff, bus-hang-only atomic shared I2C1 reset, zero runtime `ESP_ERROR_CHECK` in `BoxAudioCodec`, inline IO0 3 s factory reset (never `SystemReset`), zero `lv_refr_now` in callbacks, zero `DisplayLockGuard` in `esp_timer`.

---

## Build & Host Verification

### 1. Run Pure C++ Host Tests (Zero Hardware Required)

```bash
python3 tests/host/test_northbound_contract.py
python3 tests/host/test_duplex_echo_gate.py
python3 tests/host/test_resampler.py
python3 tests/host/test_chd_rotation.py
python3 tests/host/test_server_link_ui.py
python3 tests/host/test_display_image_decoder.py
python3 tools/privacy_scan.py
```

### 2. Build Firmware with ESP-IDF 6.1

```bash
# CHD-ESP32-S3-BOX 3.5" Landscape (Full-Duplex S2S)
idf.py -B build-chd -DSDKCONFIG=build-chd/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;boards/chd-esp32s3-box-lcd35.defaults" set-target esp32s3 build

# Xingzhi Cube 1.54" 240x240 (CubeBox, Half-Duplex)
idf.py -B build-cube -DSDKCONFIG=build-cube/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;boards/xingzhi-cube-1.54tft.defaults" set-target esp32s3 build

# Generic Headless ESP32-S3 (Zero LVGL)
idf.py -B build-headless -DSDKCONFIG=build-headless/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;boards/esp32s3-headless.defaults" set-target esp32s3 build
```

### 3. Flash Prebuilt Release Firmware (`v0.1.1`) or Local Build

Download the matching board archive + `SHA256SUMS.txt` from **[Releases (`v0.1.1`)](https://github.com/yes999zc/home-mate-gateway-esp32/releases/tag/v0.1.1)** (or flash directly from `build-<board>/`). Always use `@flash_args` so your Wi-Fi NVS (`0x9000`) and optional `assets` partition (`0x800000`) stay preserved:

```bash
esptool.py --chip esp32s3 -p /dev/cu.usbmodem* write_flash @flash_args
```

### 4. Pack Optional `assets.bin` (`0x800000`)

```bash
python3 assets/build_assets.py -o assets.bin \
  --font path/to/font_noto_sans_common_20_4.bin \
  --srmodels path/to/srmodels.bin
```

---

## Copy-Paste AI Coding Agent Quickstart

```text
Help me flash and pair my ESP32-S3 device (CHD 3.5" / Xingzhi Cube 1.54" / Headless) from https://github.com/yes999zc/home-mate-gateway-esp32 (`v0.1.1`) to my Home Mate Core `v0.5.1` at <CORE_IP>:
1. Verify `http://<CORE_IP>:8930/api/v0/status` reports `hm-core v0.5.1+` with `HM_GATEWAY_ALLOW_LAN=1` (`:8932` & UDP `:8933`).
2. Download the matching board firmware bundle from Release `v0.1.1` (verify `SHA256SUMS.txt`) or build with ESP-IDF 6.1 and run the pure C++ host tests (`python3 tests/host/test_*.py` + `python3 tools/privacy_scan.py`).
3. Flash with `esptool.py --chip esp32s3 -p <PORT> write_flash @flash_args` (never erasing `0x9000` NVS or `0x800000` assets), confirm Wi-Fi & TCP `:8932` reconnect, verify CHD 3.5" volume <= 65, and test `DisplayImage` push from the Web Console.
```

---

## Licensing

Dual-licensed following the Home Mate ecosystem convention:
- Gateway firmware: **`AGPL-3.0-only`** ([`LICENSE`](LICENSE))
- Northbound v2 protocol codec & tests: **`Apache-2.0`** ([`LICENSE-PROTOCOL-APACHE-2.0`](LICENSE-PROTOCOL-APACHE-2.0))

See [`LICENSING.md`](LICENSING.md) for details.
