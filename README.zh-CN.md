# Home Mate ESP32 设备网关

[![Website](https://img.shields.io/badge/Website-harness.fan-1f6b45?style=flat-square)](https://harness.fan)
[![Release](https://img.shields.io/badge/Release-v0.2.1-2563EB?style=flat-square)](https://github.com/yes999zc/home-mate-gateway-esp32/releases/tag/v0.2.1)
[![License: AGPL-3.0-only](https://img.shields.io/badge/License-AGPL%203.0-blue.svg)](LICENSE)
[![Protocol: Apache-2.0](https://img.shields.io/badge/Protocol-Apache%202.0-green.svg)](LICENSE-PROTOCOL-APACHE-2.0)

**简体中文** · [English](README.md) · [官方网站 (harness.fan)](https://harness.fan)

干净、独立的 **ESP-IDF 6.1** 设备网关仓库，让 ESP32-S3 桌面屏幕与语音终端通过 **Home Mate Northbound v2 协议**（TCP `:8932` NDJSON + UDP `:8933` 局域网自动发现）原生接入 **`hm-core`（`v0.7.0+`）**。

从零构建，仅保留最小官方 ESP-IDF 组件，彻底移除 `xiaozhi-esp32` 历史包袱（无 Opus、无 WebSocket、无 `78/esp-wifi-connect`、无 `lvgl_kawaii_face`）。

---

## 统一四仓 Home Mate 开源生态

| 仓库 | 最新版本 | 定位 |
| :--- | :--- | :--- |
| **[`yes999zc/home-mate`](https://github.com/yes999zc/home-mate)** | [`v0.7.2`](https://github.com/yes999zc/home-mate/releases/tag/v0.7.2) | 边缘核心大脑（`hm-core`）+ Vue 3 控制台（`DisplayImage` 投屏与摄像头视觉 LLM 管线）+ WakeNet9 唤醒接入 + 家庭主脑 Agent |
| **[`yes999zc/home-mate-gateway-linux`](https://github.com/yes999zc/home-mate-gateway-linux)** | [`v0.3.2`](https://github.com/yes999zc/home-mate-gateway-linux/releases/tag/v0.3.2) | 统一 Rust Linux 音箱网关（Echo Dot 2 & 小米 LX06 256 MB / 128 MB，免编译预编译 KWS、2 MiB 日志截断 + STFT-ERB RES） |
| **`yes999zc/home-mate-gateway-esp32`** *（本仓）* | [`v0.2.1`](https://github.com/yes999zc/home-mate-gateway-esp32/releases/tag/v0.2.1) | 全新 ESP-IDF 6.1 一仓三板 ESP32-S3 网关（CHD 3.5 寸五屏小瑞 UI + DVP 摄像头 + 实时天气 + 全双工 S2S、CubeBox 1.54 寸、无屏通用） |
| **[`yes999zc/home-mate-gateway-android`](https://github.com/yes999zc/home-mate-gateway-android)** | [`v2.6.4`](https://github.com/yes999zc/home-mate-gateway-android/releases/tag/v2.6.4) | Android 通用自适应 APK（带屏音箱、86 墙面屏、平板与斐讯 R1，含**小瑞像素桌宠**与 **R1 一键安装包**） |

---

## 小白开始前必看（硬件硬门槛 & 首次配网）

1. **硬件硬门槛（选购前必看）**：开发板必须为 **ESP32-S3 + 16 MB QIO Flash + 8 MB OPI (Octal) PSRAM**（默认分区表与音频缓冲依赖 16 MB Flash 与 8 MB OPI PSRAM；常见 4 MB / 8 MB Flash 板子烧录后会反复重启）。
2. **数据线与串口驱动**：必须使用**支持数据传输的 USB-C 数据线**（不要用纯充电线）；Windows 若在「设备管理器 → 端口 (COM 和 LPT)」看不到串口，请安装 CH340 / CP2102 驱动。
3. **局域网大脑前置**：需在局域网 NAS/电脑运行 `hm-core v0.7.0+`（开启 `HM_GATEWAY_ALLOW_LAN=1`，开放 `8932/tcp` 与 `8933/udp`），或在免 NAS 时用一台开启「允许局域网网关」的独立安卓 Core。
4. **全新板子内置热点配网（无需原版小智固件）**：首次开机未配网时，板子会自动开启名为 **`HomeMate-Setup-XXXX`** 的 Wi-Fi 热点。用手机连上该热点，浏览器打开 **`http://192.168.4.1/`**，依次填入家里的 **2.4 GHz Wi-Fi 名称/密码**、Core 局域网 IP（留空则自动 UDP 发现）与家庭令牌，保存重启即可。
5. **默认唤醒词提醒**：ESP32-S3 使用乐鑫官方 WakeNet9 模型，默认唤醒词为 **`你好小智`**（与安卓/Linux 默认的 `你好小瑞` 不同；如需确认 Core 服务配置，见 [主仓 3.9 节控制台速查表](https://github.com/yes999zc/home-mate/blob/main/README.zh-CN.md#39-首次控制台配置llm--asr--tts--s2s-全双工与唤醒词速查)）。

---

## 一仓多板与三档自适应显示

共享同一套协议与音频状态机，通过 `-DSDKCONFIG_DEFAULTS` 一键切换板型与 UI 档位：

| 板型配置 | 显示档位 | 硬件特性 | 双工 / AEC 声明 |
| :--- | :--- | :--- | :--- |
| **`chd-esp32s3-box-lcd35`** | `CONFIG_HM_UI_LANDSCAPE_35`（480×320 五屏小瑞 LVGL 9 UI：形象 + 实时天气 + 时钟 + 音频/音量 + 陀螺吃星 + `DisplayImage` 投屏） | 3.5 寸 ST7796 SPI3、硬件校准 FT6336 触控（80 Hz 轮询）、DVP 摄像头（`camera_capture`/`camera_frame`）、ICM-42607 IMU、ES8311 DAC + ES7210 TDM（`MIC1` + `MIC3` 硬件参考） | **`full`** / `aec.owner="device"` |
| **`xingzhi-cube-1.54tft`** | `CONFIG_HM_UI_COMPACT`（240×240 伙伴单屏 + `DisplayImage` 投屏） | 1.54 寸 ST7789 SPI3 80 MHz Mode 3、Simplex I2S（I2S0 TX 24 kHz + I2S1 RX 16 kHz）、三物理键（`BOOT`/`VOL+`/`VOL-`）、RTC `GPIO21` 电源锁存 | **`half`** / `aec.owner="none"` |
| **`esp32s3-headless`** | `CONFIG_HM_UI_NONE`（**彻底裁剪 LVGL**，CMake 阶段完全排除） | Kconfig 可配 I2S 麦/功放引脚、BOOT 键、可选 WS2812/GPIO 状态灯映射 `AssistantState` | **`half`** / `aec.owner="none"` |

---

## 核心特性

- **原生对接 `hm-core v0.7.0+`**：UDP `:8933` 自动发现（绑定源 IP、私有内网校验），TCP `:8932` NDJSON（`TCP_NODELAY`、PSRAM 行缓冲常态 32 KiB / 遇 `DisplayImage` 动态扩容至 768 KiB 并立即缩回、45 s `echo_health` 保活、RTT/2 时钟同步与 `WallClockSync::Reset()`、周期 Core `time_set`、多机仲裁字段与指数退避 Wi-Fi 重连），原生支持 WakeNet9 唤醒词接入、ASR 切片及 OTA 回滚确认（`esp_ota_mark_app_valid_cancel_rollback`）。
- **五屏小瑞 UI、DVP 摄像头与实时天气（CHD 3.5 寸）**：5 页可滑屏界面 + 13 个矢量图标（零 emoji）、双路实时天气（本地 Open-Meteo 兜底 + Core `weather_set`）、DVP 摄像头抓拍（`"camera"` 能力声明 + `camera_capture`/`camera_frame` 对接 Core 视觉 `camera_look` 工具）、第 4 屏 `0–100%` 音量调节（开机默认 `65`）与实时频谱、第 5 屏陀螺吃星 IMU 小游戏。
- **固定时钟音频与重采样**：CHD I2S0 固定 24 kHz 全双工不动态重配时钟，开机默认音量 `65`（支持 `0–100` 调节）；播放端 `PlaybackResampler` 平滑将 `16 / 22.05 / 24 / 44.1 / 48 kHz` 重采样至 `24 kHz`。
- **全双工 S2S 语音（`DuplexEchoGate`）**：平时默认 `half` 半双工（严禁半双工下因非唤醒人声本地停播）；收到 `ModeSet("full")` 后 3 s 内回 `ModeReport`，结合 ES7210 硬件参考 + ESP-SR AFE + 纯 C++ 可宿主机单测的 `DuplexEchoGate`（起播保护 + AEC 降级 fail-closed + 可选 2 帧/160 ms 双讲确认与 160 ms 本地 pre-roll）。
- **桌面截图/图片投屏（`DisplayImage` / `DismissImage`）**：基于 `"display_image"` 能力门控接收 PNG 与 Baseline JPEG（`SOF0`），严格拦截 `< 24 B`、`> 512 KiB`、`> 480×320` 与 Progressive JPEG（`SOF2`），支持全屏预览、点按关闭与一次性 8 s 自动退出并立即释放 PSRAM。
- **已验证硬件避坑全部保留**：FT6336 `transaction_timeout_ms = 50`、5 s 触摸与 IMU 错误退避、仅总线挂死原子重置共享 I2C1、`BoxAudioCodec` 运行期零 `ESP_ERROR_CHECK`、IO0 内联 3 s 恢复出厂（不用 `SystemReset`）、回调内零 `lv_refr_now`、`esp_timer` 内零 `DisplayLockGuard`。

---

## 构建与验证

### 1. 运行宿主机纯 C++ 协议与 DSP 单元测试（无需硬件）

```bash
for t in tests/host/test_*.py; do python3 "$t"; done
python3 tools/gen_xiaorui_assets.py --verify
python3 tools/gen_ui_icons.py --verify
python3 tools/privacy_scan.py
```

### 2. 使用 ESP-IDF 6.1 编译三款目标固件

```bash
# CHD-ESP32-S3-BOX 3.5" 横屏（全双工 S2S + 五屏 UI + DVP 摄像头）
idf.py -B build-chd -DSDKCONFIG=build-chd/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;boards/chd-esp32s3-box-lcd35.defaults" set-target esp32s3 build

# Xingzhi Cube 1.54" 240x240（CubeBox，半双工）
idf.py -B build-cube -DSDKCONFIG=build-cube/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;boards/xingzhi-cube-1.54tft.defaults" set-target esp32s3 build

# 无屏通用 ESP32-S3（彻底无 LVGL）
idf.py -B build-headless -DSDKCONFIG=build-headless/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;boards/esp32s3-headless.defaults" set-target esp32s3 build
```

### 3. 烧录预编译固件（`v0.2.1`，小白推荐免编译）

#### 方式 A：浏览器网页一键刷机（零命令行 · Chrome / Edge 插线即刷）

用 USB-C 数据线将 ESP32-S3 连上电脑，直接打开官网同源网页刷机工具——无需安装 Python 或 `esptool`：

- **中文版**：**[https://harness.fan/flash/](https://harness.fan/flash/)**
- **English**：**[https://harness.fan/en/flash/](https://harness.fan/en/flash/)**

选择对应板型（`chd-lcd35`、`cube-1.54tft` 或 `headless`）点击「连接并刷机」即可；默认仅写入 4 个安全分区（`0x0`、`0x8000`、`0xd000`、`0x20000`），完整保留已有 Wi-Fi NVS（`0x9000`）与资源分区（`0x800000`）。

#### 方式 B：离线命令行烧录（`esptool.py`）

从 **[Releases (`v0.2.1`)](https://github.com/yes999zc/home-mate-gateway-esp32/releases/tag/v0.2.1)** 下载对应板型预编译压缩包并解压（可顺手核对 `SHA256SUMS.txt`）。先在电脑安装 `esptool`（需 Python 3），务必使用 `@flash_args` 烧录以保留已有的 Wi-Fi NVS（`0x9000`）与资源分区（`0x800000`）：

```bash
# 安装烧录工具（首次执行一次即可）
pip install esptool

# Windows（把 COM3 换成设备管理器看到的串口号；若提示连接失败，按住板子 BOOT 键再轻按一下 RST 键后重试）
esptool.py --chip esp32s3 -p COM3 write_flash @flash_args

# macOS / Linux
esptool.py --chip esp32s3 -p /dev/cu.usbmodem* write_flash @flash_args
```

烧录完成重启后：
- 若之前刷过小智固件，原有 Wi-Fi 与字库/唤醒模型分区会自动沿用；
- 若是全新板子，手机连上热点 **`HomeMate-Setup-XXXX`**，浏览器打开 **`http://192.168.4.1/`** 完成配网，随后在 Core 控制台确认设备上线，喊 **`你好小智`** 验收！

### 4. 关于 `assets.bin`（`0x800000` 中文字库与 WakeNet9 资源分区）

若板子此前刷过标准小智固件，`0x800000` 资源分区已包含中文字库与 WakeNet9 唤醒词模型，按上述 `@flash_args` 烧录会完整保留、无需重刷。若是全新空白 Flash 的带屏板需要重新打包字库与 `srmodels.bin`（从 ESP-IDF 编译目录 `build-chd/srmodels/srmodels.bin` 与小智开源字体包获取），可用下方脚本生成后烧入 `0x800000`：

```bash
python3 assets/build_assets.py -o assets.bin \
  --font path/to/font_noto_sans_common_20_4.bin \
  --srmodels path/to/srmodels.bin
esptool.py --chip esp32s3 -p <串口> write_flash 0x800000 assets.bin
```

---

## AI 编程助手一键烧录与配对提示词

```text
请帮我将我的 ESP32-S3 设备（16MB Flash + 8MB OPI PSRAM，CHD 3.5 寸 / Xingzhi Cube 1.54 寸 / 无屏板）刷入 https://github.com/yes999zc/home-mate-gateway-esp32（`v0.2.1`）并接入局域网 <CORE_IP> 的 Home Mate Core `v0.7.2`：
1. 检查 `http://<CORE_IP>:8930/api/v0/status` 确认运行 `hm-core v0.7.0+` 且开启 `HM_GATEWAY_ALLOW_LAN=1`（`:8932` 与 UDP `:8933`）。
2. 从 Release `v0.2.1` 下载对应板型的预编译固件（校验 `SHA256SUMS.txt`）或使用 ESP-IDF 6.1 本地编译并运行宿主机单元测试（`for t in tests/host/test_*.py; do python3 "$t"; done` + `python3 tools/privacy_scan.py`）。
3. 帮我安装 `esptool` 并识别串口（Windows 为 `COMx`，macOS 为 `/dev/cu.usbmodem*`），执行 `esptool.py --chip esp32s3 -p <串口> write_flash @flash_args` 烧录（绝不擦除 `0x9000` NVS 或 `0x800000` 资源分区）。
4. 全新板子引导我连 `HomeMate-Setup-XXXX` 访问 `http://192.168.4.1/` 配网；验证连上 `:8932`，用默认唤醒词「你好小智」实测，并测试 Web 控制台 `DisplayImage` 投屏及（CHD 3.5 寸）五屏 UI 与摄像头抓拍。
```

---

## 许可证

沿用 Home Mate 生态双许可规范：
- 设备网关主体代码：**`AGPL-3.0-only`**（[`LICENSE`](LICENSE)）
- Northbound v2 协议编解码与契约测试：**`Apache-2.0`**（[`LICENSE-PROTOCOL-APACHE-2.0`](LICENSE-PROTOCOL-APACHE-2.0)）

详见 [`LICENSING.md`](LICENSING.md)。
