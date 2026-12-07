# CHD-ESP32-S3-BOX DVP Camera Driver Selection Record (`I2C1` / ESP-IDF 6.1)

**Decision Date**: 2026-12-06  
**Target Toolchain**: ESP-IDF v6.1 (`idf.py --version` -> `ESP-IDF v6.1`)  
**Target Board**: `chd-esp32s3-box-lcd35` (ESP32-S3, `CONFIG_HM_BOARD_CHD_BOX_LCD35=y`)  
**Selected Component**: `espressif/esp32-camera` (`~2.1.8`, resolved `2.1.8`)

---

## 1. Decision Summary

`espressif/esp32-camera` (`~2.1.8`) is selected for CHD-ESP32-S3-BOX 3.5" DVP camera integration over `espressif/esp_cam_sensor 2.6.0 + espressif/esp_video 2.5.0`.

Key reasons:
1. **Native ESP-IDF 6.1 `driver/i2c_master.h` support (`sccb-ng.c`)**: Reuses the board's existing shared `I2C1` bus (`SDA=GPIO8`, `SCL=GPIO18`) via `i2c_master_get_bus_handle(1, &bus_handle)` without touching legacy `driver/i2c.h`.
2. **Native ESP-IDF 6.x GDMA API compatibility**: `target/esp32s3/ll_cam.c` already gates `gdma_new_ahb_channel` on `ESP_IDF_VERSION_MAJOR > 5` (3-argument IDF 6.x signature).
3. **Zero dependency conflict with existing `dependencies.lock`**: `esp32-camera 2.1.8` depends only on `espressif/esp_jpeg: ^1.3.1` and `idf: '>=5.1'`. By contrast, `esp_video 2.5.0` and `esp_cam_sensor 2.6.0` pin `cmake_utilities: 0.*`, conflicting directly with `espressif/button 4.2.3` (`espressif/cmake_utilities: 1.4.1`).
4. **Minimal flash/RAM footprint**: Supports `OV2640` (`0x30`), `OV3660` (`0x3C`), and `GC0308` (`0x21`, RGB565 -> `fmt2jpg`) without pulling in V4L2/VFS/`usb_host_uvc`/`lwip` layers.

---

## 2. Candidate Comparison (Verified Against Local Component Manifests & Source)

| Evaluation Criterion | Option A: `espressif/esp32-camera` (`2.1.8`) [SELECTED] | Option B: `esp_cam_sensor` (`2.6.0`) + `esp_video` (`2.5.0`) [REJECTED] |
| :--- | :--- | :--- |
| **Dependency Graph vs `dependencies.lock`** | Clean (`esp_jpeg: ^1.3.1` only) | **CONFLICT**: both require `cmake_utilities: 0.*`, incompatible with `espressif/button 4.2.3` (`cmake_utilities: 1.4.1`) |
| **Shared `I2C1` (`driver/i2c_master.h`)** | `driver/sccb-ng.c` selected when `IDF >= 5.4` and `CONFIG_SCCB_HARDWARE_I2C_DRIVER_LEGACY=n`; calls `i2c_master_get_bus_handle(sccb_i2c_port, &bus_handle)` | Uses `esp_sccb_intf` (`1.0.0`) + `esp_cam_sensor` |
| **Legacy `driver/i2c.h` Hazard** | Zero references to legacy `i2c_*` symbols in `sccb-ng.c`; `i2c.c.obj` constructor conflict avoided (`CONFIG_CODEC_I2C_BACKWARD_COMPATIBLE=n` preserved) | N/A (blocked by dependency conflict) |
| **ESP-IDF 6.1 DMA / Clock** | `target/esp32s3/ll_cam.c` (`#if (ESP_IDF_VERSION_MAJOR > 5)`) uses IDF 6.x `gdma_new_ahb_channel(&rx_alloc_config, NULL, &cam->dma_channel_handle)` and links `esp_driver_gpio esp_driver_spi esp_driver_i2c esp_driver_ledc esp_hal_clock` | Heavy framework (`esp_driver_cam`, `usb_host_uvc: 2.5.*`, V4L2/VFS) |
| **Board Isolation** | Gated inside `if(CONFIG_HM_BOARD_CHD_BOX_LCD35)` in `main/CMakeLists.txt`; zero impact on `xingzhi-cube-1.54tft` and `esp32s3-headless` | Same if gated, but blocked by `cmake_utilities` conflict |

---

## 3. Verified Technical Facts (`esp32-camera 2.1.8`)

### 3.1 Shared `I2C1` (`sccb-ng.c`) Behavior
- `CMakeLists.txt` (lines 91–95): Compiles `driver/sccb-ng.c` whenever `idf_version >= 5.4` and `CONFIG_SCCB_HARDWARE_I2C_DRIVER_LEGACY` is unset. `Kconfig` (lines 166, 180) defaults to `CONFIG_SCCB_HARDWARE_I2C_DRIVER_NEW=y` and `CONFIG_SCCB_HARDWARE_I2C_PORT1=y`.
- `driver/sccb-ng.c` (lines 30–31, 92, 105, 209–220): Includes `"driver/i2c_master.h"` and `"driver/i2c_types.h"` (zero `driver/i2c.h`). When `esp_camera_init()` receives `.pin_sccb_sda = -1` and `.sccb_i2c_port = 1`, `esp_camera.c` (line 196) calls `SCCB_Use_Port(1)`, which leaves `sccb_owns_i2c_port = false`, obtains the existing bus via `i2c_master_get_bus_handle(1, &bus_handle)`, and adds/probes devices using `i2c_master_probe` / `i2c_master_bus_add_device`.
- On failure or deinit, `SCCB_Deinit()` (`sccb-ng.c`, lines 180–183) removes its registered SCCB device handles and returns immediately without deleting the shared `I2C1` bus (`!sccb_owns_i2c_port`).

### 3.2 `LEDC` & `LCD_CAM` Isolation from Display Backlight
- `SpiLcdPanel` (`optional_components/hm_lvgl_ui/src/spi_lcd_panel.cc`) drives LCD backlight (`GPIO47`) on `LEDC_TIMER_0` / `LEDC_CHANNEL_0` and panel SPI on `SPI3_HOST`.
- `esp_camera.c` (lines 103–105) disables LEDC XCLK on `CONFIG_IDF_TARGET_ESP32S3` (`#define CAMERA_ENABLE_OUT_CLOCK(v)`), and `target/esp32s3/ll_cam.c` (lines 331–334, 414) drives `GPIO39` via the otherwise unused `LCD_CAM` peripheral (`CAM_CLK_IDX`, `cam_clk_sel = 3`, `160 MHz / xclk_freq_hz`).
- In addition, `ChdCamera` sets `.ledc_timer = LEDC_TIMER_2` and `.ledc_channel = LEDC_CHANNEL_1` in `camera_config_t` to enforce strict channel isolation across all driver paths and contract checks.

### 3.3 Critical Pitfall & Mitigation: `0x68` Probe Collision (`SC101IOT`/`SC030IOT` vs `ICM-42607`)
- **Finding**: In `driver/include/sensor.h` (lines 76–77), `SC101IOT_SCCB_ADDR = 0x68` and `SC030IOT_SCCB_ADDR = 0x68` share the exact 7-bit I2C address of the onboard `ICM-42607` IMU (`0x68`) on `I2C1`.
- **Mechanism**: In `driver/esp_camera.c` (lines 240–245), `camera_probe()` iterates all entries in `camera_sensor[]` up to `CAMERA_MODEL_MAX` and calls `SCCB_Probe(slv_addr)` unconditionally before calling `detect()`. When no supported camera is attached (or if `0x68` is probed), `ICM-42607` ACKs `0x68`, causing `SCCB_Probe(0x68)` to call `i2c_master_bus_add_device` on `0x68`.
- **Mandatory Two-Part Mitigation**:
  1. **Sensor Kconfig Pruning (`boards/chd-esp32s3-box-lcd35.defaults`)**: Explicitly enable only `CONFIG_OV2640_SUPPORT=y`, `CONFIG_OV3660_SUPPORT=y`, and `CONFIG_GC0308_SUPPORT=y`, and disable all other camera sensor drivers (including `CONFIG_SC101IOT_SUPPORT=n` and `CONFIG_SC030IOT_SUPPORT=n`) so `0x68` sensors are never registered in `g_sensors[]` or sent camera register writes.
  2. **Initialization Ordering (`ChdBoxLcd35Board::Init()`)**: Initialize `ChdCamera::Init()` **before** `imu_.Init(i2c_bus_)`. If no camera module is present, `esp_camera_init()` fails cleanly and `esp_camera_deinit()` removes any transient SCCB device handle on `I2C1` (preserving the shared bus) before `Icm42607` binds `0x68`.

---

## 4. Hardware Contract Summary (`chd-esp32s3-box-lcd35`)

- **DVP Pins**: `XCLK=GPIO39 (16 MHz)`, `PCLK=GPIO14`, `VSYNC=GPIO42`, `HREF=GPIO41`, `D0..D7={12, 10, 9, 11, 13, 21, 38, 40}`, `PWDN=NC (-1)`, `RESET=NC (-1)`.
- **SCCB**: `.pin_sccb_sda = -1`, `.pin_sccb_scl = -1`, `.sccb_i2c_port = 1` (reuses `I2C_NUM_1` on `SDA=GPIO8`, `SCL=GPIO18`).
- **LEDC**: `.ledc_timer = LEDC_TIMER_2`, `.ledc_channel = LEDC_CHANNEL_1`.
- **Supported Sensors**: `OV2640` (`0x30`), `OV3660` (`0x3C`, with brightness `+1`, saturation `-2`), `GC0308` (`0x21`, RGB565 converted via `fmt2jpg`).
- **Protected Pins**: `GPIO1` (`ADC1_CH0` battery ADC) and `GPIO43/44` (UART0) remain untouched.
