# Licensing & Dual-Licensing Notice

Home Mate ESP32 Device Gateway (`yes999zc/home-mate-gateway-esp32`)  
Copyright (C) 2026 Bakey Zhang (@yes999zc)  
Official Website: https://mymate.homes

## 1. Open-Source License (`AGPL-3.0-only`)

This repository is free and open-source software licensed under the **GNU Affero General Public License, Version 3.0 (`AGPL-3.0-only`)**. See [`LICENSE`](LICENSE) for the complete verbatim license text.

## 2. Northbound v2 Gateway Protocol Specification Exception (`Apache-2.0`)

The Home Mate Northbound v2 Device Gateway wire protocol codec and contract definitions in `main/protocol/northbound_frames.h`, `main/protocol/northbound_frames.cc`, `main/protocol/image_validator.h`, and `tests/host/` are additionally licensed under the **Apache License, Version 2.0** (see [`LICENSE-PROTOCOL-APACHE-2.0`](LICENSE-PROTOCOL-APACHE-2.0)), enabling independent hardware gateways and DIY clients to interoperate over the protocol without AGPL-3.0 copyleft obligations.

## 3. Commercial OEM & Closed-Source Licensing

For commercial hardware pre-installation, OEM distribution, or proprietary closed-source derivatives without AGPL-3.0 source-disclosure obligations, please contact the copyright holder via https://mymate.homes.

## 4. Third-Party Notices

See [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) for the complete attribution table and license texts. Key notices:

- **Chromium Offline T-Rex Sprites (`BSD-3-Clause`)**: Monochrome sprite pixels in `optional_components/hm_lvgl_ui/include/chrome_dino_sprites.h` are derived from the Chromium project; see [`NOTICE-chromium.txt`](NOTICE-chromium.txt).
- **`espressif/esp-sr` (`ESPRESSIF MIT License` — hardware-scoped)**: Fetched at build time (`==2.4.7`) via the ESP-IDF Component Manager. Licensed by Espressif Systems (Shanghai) Pte Ltd **exclusively for use on Espressif Systems hardware products** (not a general-purpose MIT license).
- **`78/xiaozhi-fonts` (`Apache-2.0`)**: Binary `.cbin` LVGL font loader in `optional_components/hm_lvgl_ui/src/cbin_font.c` and `optional_components/hm_lvgl_ui/include/cbin_font.h` is derived from `78/xiaozhi-fonts` under the Apache License, Version 2.0.
- **Google Noto Sans CJK (`SIL OFL-1.1`)**: Optional runtime CJK glyph binary packaged externally into the `0x800000` `assets` partition via `assets/build_assets.py` (not committed in this repository) is governed by the SIL Open Font License, Version 1.1.
- **Other ESP-IDF Components**: ESP-IDF (`Apache-2.0`), `espressif/cjson` (`MIT`), `espressif/esp_codec_dev` (`Apache-2.0`), `espressif/button` (`Apache-2.0`), `espressif/led_strip` (`Apache-2.0`), and optional UI components (`lvgl/lvgl` `MIT`, `espressif/esp_lvgl_port` `Apache-2.0`, `espressif/esp_lcd_touch_ft5x06` `Apache-2.0`, `espressif/esp_lcd_touch_gt911` `Apache-2.0`) are fetched at build time under their respective upstream licenses.
