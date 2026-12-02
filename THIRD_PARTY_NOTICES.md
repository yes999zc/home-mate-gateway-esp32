# Third-Party Notices

This document lists third-party code, assets, and build-time components used by `home-mate-gateway-esp32` together with their upstream licenses and distribution scope.

## 1. Vendored / Derived Code in This Repository

| Component | Location in Repository | Upstream Project | License | Notes |
| --- | --- | --- | --- | --- |
| Offline T-Rex runner sprites | `optional_components/hm_lvgl_ui/include/chrome_dino_sprites.h` | Chromium (`offline` error page) | `BSD-3-Clause` | Copyright 2014 The Chromium Authors. See [`NOTICE-chromium.txt`](NOTICE-chromium.txt). |
| LVGL `.cbin` binary font loader | `optional_components/hm_lvgl_ui/src/cbin_font.c`, `optional_components/hm_lvgl_ui/include/cbin_font.h` | `78/xiaozhi-fonts` | `Apache-2.0` | Loads mmap'd `.cbin` LVGL 9 font binaries from the external `assets` partition (`0x800000`). |

## 2. External Runtime Assets (Not Committed in Repository)

| Asset | Packaging Tool | Upstream Project | License | Notes |
| --- | --- | --- | --- | --- |
| Noto Sans CJK font `.cbin` | `assets/build_assets.py` | Google Noto Fonts (Noto Sans CJK) | `SIL OFL-1.1` | Optional runtime CJK font flashed to the `assets` partition (`0x800000`); falls back to LVGL built-in Montserrat when absent. |

## 3. Build-Time Managed Components (ESP-IDF Component Manager)

| Component | Version Constraint | License | Scope / Notes |
| --- | --- | --- | --- |
| `espressif/esp-sr` | `==2.4.7` | **ESPRESSIF MIT License** | **Hardware-scoped to Espressif Systems chips only** (see verbatim notice below). Provides AFE (`"MR"`/`"M"`) and WakeNet9. |
| `espressif/esp-dsp` | `1.8.0` (transitive via `esp-sr`) | `Apache-2.0` | DSP vector/FFT primitives required by `espressif/esp-sr`. |
| `espressif/dl_fft` | `0.8.0` (transitive via `esp-sr`) | `MIT` | Lightweight FFT library required by `espressif/esp-sr`. |
| `espressif/cjson` | `^1.7.19` | `MIT` | JSON serialization/parsing for Northbound v2 frames. |
| `espressif/esp_codec_dev` | `~1.6.2` | `Apache-2.0` | ES8311 DAC and ES7210 TDM ADC drivers. |
| `espressif/button` | `~4.2.1` | `Apache-2.0` | GPIO button debouncing (`iot_button`). |
| `espressif/cmake_utilities` | `1.4.1` (transitive via `button`) | `Apache-2.0` | CMake build helpers required by `espressif/button`. |
| `espressif/led_strip` | `~3.0.3` | `Apache-2.0` | Optional WS2812 RGB status LED on headless boards. |
| `lvgl/lvgl` | `~9.5.0` | `MIT` | Optional (`optional_components/hm_lvgl_ui`); completely excluded in `CONFIG_HM_UI_NONE` headless builds. |
| `espressif/esp_lvgl_port` | `~2.9.0` | `Apache-2.0` | Optional (`optional_components/hm_lvgl_ui`); excluded in headless builds. |
| `espressif/esp_lcd_touch` | `1.2.1` (transitive via touch drivers) | `Apache-2.0` | Optional touch core abstraction; excluded in headless builds. |
| `espressif/esp_lcd_touch_ft5x06` | `^1.1.1` | `Apache-2.0` | Optional (`optional_components/hm_lvgl_ui`); excluded in headless builds. |
| `espressif/esp_lcd_touch_gt911` | `^1.2.1` | `Apache-2.0` | Optional (`optional_components/hm_lvgl_ui`); excluded in headless builds. |

## 4. Verbatim Hardware-Scoped Notice (`espressif/esp-sr`)

```text
ESPRESSIF MIT License

Copyright (c) 2018 <ESPRESSIF SYSTEMS (SHANGHAI) PTE LTD>

Permission is hereby granted for use on all ESPRESSIF SYSTEMS products, in which case,
it is free of charge, to any person obtaining a copy of this software and associated
documentation files (the "Software"), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the Software is furnished
to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or
substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```
