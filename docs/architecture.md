# Architecture — `home-mate-gateway-esp32`

## Layering & Ownership

1. **Board Layer (`main/board/`)**: Owns GPIO/I2C/SPI/I2S initialization, hardware audio codec (`BoxAudioCodec` or `SimplexAudioCodec`), buttons, battery `PowerManager`, and `AssetsPartition` (`0x800000` mmap).
2. **Audio & Acoustic Layer (`main/audio/`)**: Owns ESP-SR AFE 2.4.7 (`"MR"` hardware-reference AEC on CHD, `"M"` on simplex boards), WakeNet9 wake gating (suppressed while muted or in full-duplex S2S), `PlaybackResampler` (16/22.05/24/44.1/48 kHz → 24 kHz), `Stereo24kTo16kDownsampler`, and pure C++ `DuplexEchoGate`.
3. **Protocol Layer (`main/protocol/`)**: Owns Northbound v2 JSON codec (`northbound_frames.cc`), `ValidateDisplayImage` (`image_validator.h`), UDP `:8933` source-IP-pinned discovery (`discovery.cc`), and TCP `:8932` NDJSON client (`northbound_client.cc`) with PSRAM 32 KiB steady / 768 KiB peak line buffer.
4. **Presentation Layer (`main/ui/` + optional `optional_components/hm_lvgl_ui/`)**: Decoupled behind `DisplayInterface`. Headless builds (`CONFIG_HM_UI_NONE=y`) exclude `optional_components/hm_lvgl_ui/` before ESP-IDF Component Manager runs, eliminating LVGL, `esp_lvgl_port`, and touch drivers completely.
