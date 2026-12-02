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

- Offline T-Rex sprite pixels in `components/hm_lvgl_ui/include/chrome_dino_sprites.h` are derived from the Chromium project (BSD-3-Clause); see [`NOTICE-chromium.txt`](NOTICE-chromium.txt).
- ESP-IDF, ESP-SR, `esp_codec_dev`, `esp_lvgl_port`, and LVGL are fetched at build time via the ESP-IDF Component Manager under their respective upstream licenses.
