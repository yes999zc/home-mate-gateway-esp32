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
| `lodepng` (bundled in `lvgl/lvgl` `9.5.0`, `src/libs/lodepng/`) | `20230410` | `Zlib` | Copyright (c) 2005-2023 Lode Vandevenne. Used by `optional_components/hm_lvgl_ui/src/display_image_decoder.cc` (`lodepng_decode32`); compiled only in LCD UI builds (excluded when `CONFIG_HM_UI_NONE` is set in headless builds). See verbatim notice in §5. |
| `tjpgd` / TJpgDec (bundled in `lvgl/lvgl` `9.5.0`, `src/libs/tjpgd/`) | `R0.03 (2021)` | `TJpgDec` (permissive license) | Copyright (C) 2021, ChaN, all right reserved. Used by `optional_components/hm_lvgl_ui/src/display_image_decoder.cc` (`jd_prepare`, `jd_decomp`); compiled only in LCD UI builds (excluded when `CONFIG_HM_UI_NONE` is set in headless builds). See verbatim notice in §5. |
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

## 5. Verbatim Bundled Image Decoder Notices (`lvgl/lvgl` `9.5.0` — LCD UI Builds Only)

Both `lodepng` and `tjpgd` are bundled inside `lvgl/lvgl` (`9.5.0`) and included directly by `optional_components/hm_lvgl_ui/src/display_image_decoder.cc`. Both decoders are compiled **only** in LCD UI builds (`hm_lvgl_ui` is completely excluded when `CONFIG_HM_UI_NONE` is set in headless builds).

### `lodepng` (`20230410` — `Zlib`)

Source in `lvgl/lvgl` `9.5.0`: `src/libs/lodepng/lodepng.h`

```text
LodePNG version 20230410

Copyright (c) 2005-2023 Lode Vandevenne

This software is provided 'as-is', without any express or implied
warranty. In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

    1. The origin of this software must not be misrepresented; you must not
    claim that you wrote the original software. If you use this software
    in a product, an acknowledgment in the product documentation would be
    appreciated but is not required.

    2. Altered source versions must be plainly marked as such, and must not be
    misrepresented as being the original software.

    3. This notice may not be removed or altered from any source
    distribution.
```

### `tjpgd` / TJpgDec (`R0.03 (2021)` — `TJpgDec` Permissive License)

Source in `lvgl/lvgl` `9.5.0`: `src/libs/tjpgd/tjpgd.c`, `src/libs/tjpgd/LICENSE.txt`

```text
TJpgDec - Tiny JPEG Decompressor R0.03                      (C)ChaN, 2021

The TJpgDec is a generic JPEG decompressor module for tiny embedded systems.
This is a free software that opened for education, research and commercial
 developments under license policy of following terms.

 Copyright (C) 2021, ChaN, all right reserved.

* The TJpgDec module is a free software and there is NO WARRANTY.
* No restriction on use. You can use, modify and redistribute it for
  personal, non-profit or commercial products UNDER YOUR RESPONSIBILITY.
* Redistributions of source code must retain the above copyright notice.
```

