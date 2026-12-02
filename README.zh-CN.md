# Home Mate ESP32 设备网关

[![License: AGPL-3.0-only](https://img.shields.io/badge/License-AGPL%203.0-blue.svg)](LICENSE)
[![Protocol: Apache-2.0](https://img.shields.io/badge/Protocol-Apache%202.0-green.svg)](LICENSE-PROTOCOL-APACHE-2.0)

**中文文档** | [English](README.md)

干净、独立的 **ESP-IDF 6.1** 设备网关仓库，让 ESP32-S3 桌面屏幕与语音终端通过 **Home Mate Northbound v2 协议**（TCP `:8932` NDJSON + UDP `:8933` 局域网自动发现）原生接入 **`hm-core`（`v0.4.0+`）**。

从零构建，仅保留最小官方 ESP-IDF 组件，彻底移除 `xiaozhi-esp32` 历史包袱（无 Opus、无 WebSocket、无 `78/esp-wifi-connect`、无相机 MVP、无 `lvgl_kawaii_face`）。

---

## 一仓多板与三档自适应显示

共享同一套协议与音频状态机，通过 `-DSDKCONFIG_DEFAULTS` 一键切换板型与 UI 档位：

| 板型配置 | 显示档位 | 硬件特性 | 双工 / AEC 声明 |
| :--- | :--- | :--- | :--- |
| **`chd-esp32s3-box-lcd35`** | `CONFIG_HM_UI_LANDSCAPE_35`（480×320 纸墨 Persona Phase B A/B/C/D + 恐龙 + 字幕 + `DisplayImage` 投屏） | 3.5 寸 ST7796 SPI3、FT6336 加固触控、ICM-42607 Y 轴 0°/180° 自动旋转、ES8311 DAC + ES7210 TDM（`MIC1` + `MIC3` 硬件参考） | **`full`** / `aec.owner="device"` |
| **`xingzhi-cube-1.54tft`** | `CONFIG_HM_UI_COMPACT`（240×240 伙伴单屏 + `DisplayImage` 投屏） | 1.54 寸 ST7789 SPI3 80 MHz Mode 3、Simplex I2S（I2S0 TX 24 kHz + I2S1 RX 16 kHz）、三物理键（`BOOT`/`VOL+`/`VOL-`）、RTC `GPIO21` 电源锁存 | **`half`** / `aec.owner="none"` |
| **`esp32s3-headless`** | `CONFIG_HM_UI_NONE`（**彻底裁剪 LVGL**，CMake 阶段完全排除） | Kconfig 可配 I2S 麦/功放引脚、BOOT 键、可选 WS2812/GPIO 状态灯映射 `AssistantState` | **`half`** / `aec.owner="none"` |

---

## 核心特性

- **原生对接 `hm-core v0.4.0+`**：UDP `:8933` 自动发现（绑定源 IP、私有内网校验），TCP `:8932` NDJSON（`TCP_NODELAY`、PSRAM 行缓冲常态 32 KiB / 遇 `DisplayImage` 动态扩容至 768 KiB 并立即缩回、45 s `echo_health` 保活）。
- **固定时钟音频与重采样**：CHD I2S0 固定 24 kHz 全双工不动态重配时钟，默认音量上限 ≤ 65 防止倒放削波；播放端 `PlaybackResampler` 平滑将 `16 / 22.05 / 24 / 44.1 / 48 kHz` 重采样至 `24 kHz`。
- **全双工 S2S 语音（`DuplexEchoGate`）**：平时默认 `half` 半双工（严禁半双工下因非唤醒人声本地停播）；收到 `ModeSet("full")` 后 3 s 内回 `ModeReport`，结合 ES7210 硬件参考 + ESP-SR AFE + 纯 C++ 可宿主机单测的 `DuplexEchoGate`（起播保护 + AEC 降级 fail-closed + 可选 2 帧/160 ms 双讲确认与 160 ms 本地 pre-roll）。
- **桌面截图/图片投屏（`DisplayImage` / `DismissImage`）**：基于 `"display_image"` 能力门控接收 PNG 与 Baseline JPEG（`SOF0`），严格拦截 `< 24 B`、`> 512 KiB`、`> 480×320` 与 Progressive JPEG（`SOF2`），支持全屏预览、点按关闭与一次性 8 s 自动退出并立即释放 PSRAM。
- **已验证硬件避坑全部保留**：FT6336 `transaction_timeout_ms = 50`、5 s 触摸与 IMU 错误退避、仅总线挂死原子重置共享 I2C1、`BoxAudioCodec` 运行期零 `ESP_ERROR_CHECK`、IO0 内联 3 s 恢复出厂（不用 `SystemReset`）、回调内零 `lv_refr_now`、`esp_timer` 内零 `DisplayLockGuard`。

---

## 构建与验证

### 1. 运行宿主机纯 C++ 协议与 DSP 单元测试（无需硬件）

```bash
python3 tests/host/test_northbound_contract.py
python3 tests/host/test_duplex_echo_gate.py
python3 tests/host/test_resampler.py
python3 tests/host/test_chd_rotation.py
python3 tests/host/test_server_link_ui.py
python3 tests/host/test_display_image_decoder.py
python3 tools/privacy_scan.py
```

### 2. 使用 ESP-IDF 6.1 编译三款目标固件

```bash
# CHD-ESP32-S3-BOX 3.5" 横屏（全双工 S2S）
idf.py -B build-chd -DSDKCONFIG=build-chd/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;boards/chd-esp32s3-box-lcd35.defaults" set-target esp32s3 build

# Xingzhi Cube 1.54" 240x240（CubeBox，半双工）
idf.py -B build-cube -DSDKCONFIG=build-cube/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;boards/xingzhi-cube-1.54tft.defaults" set-target esp32s3 build

# 无屏通用 ESP32-S3（彻底无 LVGL）
idf.py -B build-headless -DSDKCONFIG=build-headless/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;boards/esp32s3-headless.defaults" set-target esp32s3 build
```

### 3. 打包 `assets.bin`（`0x800000` 分区）

```bash
python3 assets/build_assets.py -o assets.bin \
  --font path/to/font_noto_sans_common_20_4.bin \
  --srmodels path/to/srmodels.bin
```

---

## 许可证

沿用 Home Mate 生态双许可规范：
- 设备网关主体代码：**`AGPL-3.0-only`**（[`LICENSE`](LICENSE)）
- Northbound v2 协议编解码与契约测试：**`Apache-2.0`**（[`LICENSE-PROTOCOL-APACHE-2.0`](LICENSE-PROTOCOL-APACHE-2.0)）

详见 [`LICENSING.md`](LICENSING.md)。
