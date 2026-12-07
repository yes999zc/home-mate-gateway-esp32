// SPDX-License-Identifier: AGPL-3.0-only
// TDK InvenSense ICM-42607-P/C accelerometer + 0/180 deg gravity rotation controller.
// Pure C++ ScreenRotationController is host-testable without ESP-IDF.

#ifndef HM_BOARD_ICM42607_H_
#define HM_BOARD_ICM42607_H_

#include <cstdint>
#include <cstdlib>
#include <string>

#ifdef ESP_PLATFORM
#include <driver/i2c_master.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

namespace hm {

enum class ScreenRotationMode : uint8_t {
    kAuto = 0,
    kFixed0 = 1,
    kFixed180 = 2,
};

enum class GravityAxis : uint8_t {
    kAxisX = 0,
    kAxisY = 1,
};

inline const char* RotationModeToString(ScreenRotationMode mode) {
    switch (mode) {
        case ScreenRotationMode::kFixed0:
            return "0";
        case ScreenRotationMode::kFixed180:
            return "180";
        case ScreenRotationMode::kAuto:
        default:
            return "auto";
    }
}

inline bool ParseRotationMode(const std::string& raw, ScreenRotationMode* out) {
    if (out == nullptr) {
        return false;
    }
    if (raw == "auto") {
        *out = ScreenRotationMode::kAuto;
        return true;
    }
    if (raw == "0") {
        *out = ScreenRotationMode::kFixed0;
        return true;
    }
    if (raw == "180") {
        *out = ScreenRotationMode::kFixed180;
        return true;
    }
    return false;
}

class ScreenRotationController {
public:
    struct Config {
        GravityAxis vertical_axis = GravityAxis::kAxisY;
        bool rotated180_when_positive = false;
        int16_t tilt_threshold_mg = 500;  // ~30 deg from flat
        uint8_t debounce_samples = 2;     // 2 x 500 ms = 1.0 s steady hold
        bool default_rotated_180 = true;  // fallback when flat or no IMU
    };

    explicit ScreenRotationController(Config cfg)
        : cfg_(cfg), rotated_180_(cfg.default_rotated_180) {
        if (cfg_.debounce_samples == 0) {
            cfg_.debounce_samples = 1;
        }
        if (cfg_.tilt_threshold_mg < 100) {
            cfg_.tilt_threshold_mg = 100;
        }
    }

    ScreenRotationMode mode() const { return mode_; }
    bool rotated_180() const { return rotated_180_; }
    int angle() const { return rotated_180_ ? 180 : 0; }
    bool has_accel() const { return has_accel_; }
    int16_t last_ax_mg() const { return last_ax_mg_; }
    int16_t last_ay_mg() const { return last_ay_mg_; }
    int16_t last_az_mg() const { return last_az_mg_; }

    bool SetMode(ScreenRotationMode mode) {
        mode_ = mode;
        pending_count_ = 0;
        const bool prev = rotated_180_;
        if (mode_ == ScreenRotationMode::kFixed0) {
            rotated_180_ = false;
        } else if (mode_ == ScreenRotationMode::kFixed180) {
            rotated_180_ = true;
        } else if (has_accel_) {
            bool want_180 = false;
            if (ClassifyVertical(last_ax_mg_, last_ay_mg_, &want_180)) {
                rotated_180_ = want_180;
            }
        }
        return rotated_180_ != prev;
    }

    bool SeedFromAccel(int16_t ax_mg, int16_t ay_mg, int16_t az_mg) {
        RecordAccel(ax_mg, ay_mg, az_mg);
        pending_count_ = 0;
        if (mode_ != ScreenRotationMode::kAuto) {
            return false;
        }
        bool want_180 = false;
        if (!ClassifyVertical(ax_mg, ay_mg, &want_180)) {
            return false;
        }
        const bool changed = (want_180 != rotated_180_);
        rotated_180_ = want_180;
        return changed;
    }

    bool UpdateAccel(int16_t ax_mg, int16_t ay_mg, int16_t az_mg) {
        RecordAccel(ax_mg, ay_mg, az_mg);
        if (mode_ != ScreenRotationMode::kAuto) {
            pending_count_ = 0;
            return false;
        }
        bool want_180 = false;
        if (!ClassifyVertical(ax_mg, ay_mg, &want_180)) {
            pending_count_ = 0;
            return false;
        }
        if (want_180 == rotated_180_) {
            pending_count_ = 0;
            return false;
        }
        if (pending_count_ == 0 || pending_target_ != want_180) {
            pending_target_ = want_180;
            pending_count_ = 1;
        } else {
            ++pending_count_;
        }
        if (pending_count_ >= cfg_.debounce_samples) {
            rotated_180_ = want_180;
            pending_count_ = 0;
            return true;
        }
        return false;
    }

private:
    void RecordAccel(int16_t ax_mg, int16_t ay_mg, int16_t az_mg) {
        last_ax_mg_ = ax_mg;
        last_ay_mg_ = ay_mg;
        last_az_mg_ = az_mg;
        has_accel_ = true;
    }

    bool ClassifyVertical(int16_t ax_mg, int16_t ay_mg, bool* want_180) const {
        const int16_t v = (cfg_.vertical_axis == GravityAxis::kAxisX) ? ax_mg : ay_mg;
        if (v >= cfg_.tilt_threshold_mg) {
            *want_180 = cfg_.rotated180_when_positive;
            return true;
        }
        if (v <= -cfg_.tilt_threshold_mg) {
            *want_180 = !cfg_.rotated180_when_positive;
            return true;
        }
        return false;
    }

    Config cfg_;
    ScreenRotationMode mode_ = ScreenRotationMode::kAuto;
    bool rotated_180_ = true;
    bool pending_target_ = false;
    uint8_t pending_count_ = 0;
    bool has_accel_ = false;
    int16_t last_ax_mg_ = 0;
    int16_t last_ay_mg_ = 0;
    int16_t last_az_mg_ = 0;
};

#ifdef ESP_PLATFORM
class Icm42607 {
public:
    static constexpr uint8_t kAddrPrimary = 0x68;
    static constexpr uint8_t kAddrAlt = 0x69;
    static constexpr uint8_t kRegAccelDataX1 = 0x0B;
    static constexpr uint8_t kRegPwrMgmt0 = 0x1F;
    static constexpr uint8_t kRegAccelConfig0 = 0x21;
    static constexpr uint8_t kRegWhoAmI = 0x75;
    static constexpr uint8_t kWhoAmI42607P = 0x60;
    static constexpr uint8_t kWhoAmI42607C = 0x61;
    static constexpr uint8_t kWhoAmI42670P = 0x67;
    static constexpr uint8_t kAccelConfig4g50Hz = 0x4A;
    static constexpr uint8_t kPwrAccelLowNoise = 0x03;
    static constexpr int32_t kLsbPerG = 8192;

    bool Init(i2c_master_bus_handle_t bus) {
        if (bus == nullptr) {
            return false;
        }
        static constexpr uint8_t kCandidates[] = {kAddrPrimary, kAddrAlt};
        for (int probe_try = 0; probe_try < 5; ++probe_try) {
            if (probe_try > 0) {
                vTaskDelay(pdMS_TO_TICKS(30));
            }
            for (uint8_t addr : kCandidates) {
                if (i2c_master_probe(bus, addr, 50) != ESP_OK) {
                    continue;
                }
                i2c_device_config_t dev_cfg = {};
                dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
                dev_cfg.device_address = addr;
                dev_cfg.scl_speed_hz = 400000;
                i2c_master_dev_handle_t handle = nullptr;
                if (i2c_master_bus_add_device(bus, &dev_cfg, &handle) != ESP_OK) {
                    continue;
                }
                uint8_t who = 0;
                if (!ReadRegs(handle, kRegWhoAmI, &who, 1)) {
                    i2c_master_bus_rm_device(handle);
                    continue;
                }
                if (who != kWhoAmI42607P && who != kWhoAmI42607C && who != kWhoAmI42670P) {
                    ESP_LOGW("HM_IMU", "addr 0x%02X unexpected WHO_AM_I=0x%02X", addr, who);
                    i2c_master_bus_rm_device(handle);
                    continue;
                }
                bool writes_ok = false;
                for (int attempt = 0; attempt < 3 && !writes_ok; ++attempt) {
                    if (attempt > 0) {
                        vTaskDelay(pdMS_TO_TICKS(15));
                    }
                    writes_ok = WriteReg(handle, kRegAccelConfig0, kAccelConfig4g50Hz) &&
                                WriteReg(handle, kRegPwrMgmt0, kPwrAccelLowNoise);
                }
                if (!writes_ok) {
                    ESP_LOGW("HM_IMU", "addr 0x%02X init write failed after retries", addr);
                    i2c_master_bus_rm_device(handle);
                    continue;
                }
                dev_ = handle;
                addr_ = addr;
                who_am_i_ = who;
                ready_ = true;
                vTaskDelay(pdMS_TO_TICKS(30));
                ESP_LOGI("HM_IMU", "ICM42607 ready at 0x%02X WHO_AM_I=0x%02X", addr_, who_am_i_);
                return true;
            }
        }
        ESP_LOGW("HM_IMU", "ICM42607 not detected on I2C bus (auto-rotate disabled)");
        return false;
    }

    bool ready() const { return ready_; }
    uint8_t addr() const { return addr_; }
    uint8_t who_am_i() const { return who_am_i_; }
    esp_err_t last_err() const { return last_err_; }

    bool ReadAccelMg(int16_t* ax_mg, int16_t* ay_mg, int16_t* az_mg) {
        if (!ready_ || dev_ == nullptr || ax_mg == nullptr || ay_mg == nullptr ||
            az_mg == nullptr) {
            last_err_ = ESP_ERR_INVALID_STATE;
            return false;
        }
        uint8_t buf[6] = {0};
        const esp_err_t err = ReadRegsErr(dev_, kRegAccelDataX1, buf, sizeof(buf));
        last_err_ = err;
        if (err != ESP_OK) {
            return false;
        }
        const int16_t rx = static_cast<int16_t>((static_cast<uint16_t>(buf[0]) << 8) | buf[1]);
        const int16_t ry = static_cast<int16_t>((static_cast<uint16_t>(buf[2]) << 8) | buf[3]);
        const int16_t rz = static_cast<int16_t>((static_cast<uint16_t>(buf[4]) << 8) | buf[5]);
        if (rx == INT16_MIN || ry == INT16_MIN || rz == INT16_MIN) {
            last_err_ = ESP_ERR_NOT_FINISHED;
            return false;
        }
        *ax_mg = static_cast<int16_t>((static_cast<int32_t>(rx) * 1000) / kLsbPerG);
        *ay_mg = static_cast<int16_t>((static_cast<int32_t>(ry) * 1000) / kLsbPerG);
        *az_mg = static_cast<int16_t>((static_cast<int32_t>(rz) * 1000) / kLsbPerG);
        return true;
    }

private:
    static bool WriteReg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val) {
        const uint8_t payload[2] = {reg, val};
        return i2c_master_transmit(dev, payload, sizeof(payload), 25) == ESP_OK;
    }

    static esp_err_t ReadRegsErr(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t* out,
                                 size_t len) {
        return i2c_master_transmit_receive(dev, &reg, 1, out, len, 25);
    }

    static bool ReadRegs(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t* out, size_t len) {
        return ReadRegsErr(dev, reg, out, len) == ESP_OK;
    }

    i2c_master_dev_handle_t dev_ = nullptr;
    uint8_t addr_ = 0;
    uint8_t who_am_i_ = 0;
    bool ready_ = false;
    esp_err_t last_err_ = ESP_OK;
};
#endif  // ESP_PLATFORM

}  // namespace hm

#endif  // HM_BOARD_ICM42607_H_
