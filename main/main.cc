// SPDX-License-Identifier: AGPL-3.0-only
// Home Mate ESP32-S3 Gateway — Application Entry & Northbound v2 Orchestrator.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_ota_ops.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <memory>
#include <nvs_flash.h>
#include <string>
#include <sys/time.h>
#include <vector>

#include "audio/audio_pipeline.h"
#include "board/assets_partition.h"
#include "board/board.h"
#include "net/weather_fetcher.h"
#include "net/wifi_provisioning.h"
#include "protocol/clock_sync.h"
#include "protocol/discovery.h"
#include "protocol/image_validator.h"
#include "protocol/northbound_client.h"
#include "protocol/northbound_frames.h"
#include "ui/ui_log.h"

namespace {

using hm::UiLog;
using hm::UiLogLevel;
using hm::UiLogSource;

constexpr const char* kTag = "HM_MAIN";
constexpr const char* kEsp32ProfileVersion = "esp32s3-afe-v1";

void ConfirmOtaAppValidIfPending() {
    const esp_partition_t* running = esp_ota_get_running_partition();
    if (running == nullptr) {
        ESP_LOGI(kTag, "OTA state check skipped: no running partition descriptor");
        return;
    }
    esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
    const esp_err_t state_err = esp_ota_get_state_partition(running, &ota_state);
    if (state_err == ESP_OK && ota_state == ESP_OTA_IMG_PENDING_VERIFY) {
        const esp_err_t confirm_err = esp_ota_mark_app_valid_cancel_rollback();
        if (confirm_err == ESP_OK) {
            ESP_LOGI(kTag, "OTA image confirmed valid on '%s' (rollback cancelled)",
                     running->label);
        } else {
            ESP_LOGW(kTag, "OTA confirm valid failed on '%s': %s", running->label,
                     esp_err_to_name(confirm_err));
        }
    } else if (state_err == ESP_OK) {
        ESP_LOGI(kTag, "OTA image on '%s' already valid/non-pending (state=%d)",
                 running->label, static_cast<int>(ota_state));
    } else {
        ESP_LOGI(kTag, "Non-OTA/blank otadata boot on '%s' (%s); rollback confirm skipped",
                 running->label, esp_err_to_name(state_err));
    }
}

class GatewayApp {
public:
    void Run() {
        // Default local timezone to China Standard Time (UTC+8) so localtime_r() matches
        // wall-clock display after Core projects UTC epoch via TimeSet.
        setenv("TZ", "CST-8", 1);
        tzset();

        esp_err_t ret = nvs_flash_init();
        if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
            ESP_ERROR_CHECK(nvs_flash_erase());
            ret = nvs_flash_init();
        }
        ESP_ERROR_CHECK(ret);

        UiLog::GetInstance().Add(UiLogLevel::kInfo, UiLogSource::kBoot, "BOOT",
                                 "Home Mate ESP32 v%s", hm::GatewayVersion());

        assets_.Mount();
        srmodel_list_t* sr_models = assets_.LoadSrModels();

        board_ = hm::CreateSelectedBoard();
        action_queue_ = xQueueCreate(16, sizeof(UiActionEvent));
        hm::BoardCallbacks bcb;
        // Never block esp_timer or LVGL callbacks with DisplayLockGuard/TCP/I2S/NVS:
        // enqueue every button/touch action for execution on the app main task.
        bcb.on_action_press = [this]() { EnqueueAction(UiActionKind::kActionPress, 0); };
        bcb.on_mute_toggle = [this]() { EnqueueAction(UiActionKind::kMuteToggle, 0); };
        bcb.on_volume_step = [this](int delta) { EnqueueAction(UiActionKind::kVolumeStep, delta); };
        bcb.on_brightness_cycle = [this]() { EnqueueAction(UiActionKind::kBrightnessCycle, 0); };
        bcb.on_factory_reset = [this]() { EnqueueAction(UiActionKind::kFactoryReset, 0); };
        bcb.on_rotation_persist = [this](bool rotated) {
            // Store latest rotation in a lossless coalescing mailbox so NVS persistence
            // is never dropped even if action_queue_ is full, and wake the main loop.
            pending_rotation_persist_.store(rotated ? 1 : 0, std::memory_order_release);
            EnqueueAction(UiActionKind::kPersistRotation, rotated ? 1 : 0);
        };
        bcb.on_camera_capture_press = [this]() {
            EnqueueAction(UiActionKind::kCameraCapturePress, 0);
        };
        bcb.on_touch_activity = [this]() { NotifyActivityAsync(); };
        bcb.on_page_persist = [this](uint8_t page) {
            pending_page_persist_.store(static_cast<int>(page), std::memory_order_release);
            EnqueueAction(UiActionKind::kPersistPage, static_cast<int>(page));
        };
        bcb.on_brightness_persist = [this](uint8_t pct) {
            pending_brightness_persist_.store(static_cast<int>(pct), std::memory_order_release);
            EnqueueAction(UiActionKind::kPersistBrightness, static_cast<int>(pct));
        };
        bcb.on_camera_flip_persist = [this](bool flipped) {
            pending_cam_flip_persist_.store(flipped ? 1 : 0, std::memory_order_release);
            EnqueueAction(UiActionKind::kPersistCameraFlip, flipped ? 1 : 0);
        };
        board_->Init(std::move(bcb));

        if (board_->HasCamera()) {
            cam_queue_ = xQueueCreate(2, sizeof(CameraCaptureRequest));
            if (cam_queue_ != nullptr) {
                xTaskCreatePinnedToCore(CameraTaskEntry, "hm_cam", 8192, this, 3, nullptr, 0);
            }
        }

        if (auto* disp = board_->GetDisplay(); disp != nullptr) {
            if (const void* font_bin = assets_.GetTextFontBinary(); font_bin != nullptr) {
                disp->InstallCbinFont(font_bin);
            }
            disp->SetAssetResolver(
                [this](const std::string& name, const void** out_ptr, size_t* out_size) {
                    return assets_.GetAsset(name, out_ptr, out_size);
                });
            disp->SetActivePage(board_->LoadSavedPage());
            disp->SetCameraState(board_->HasCamera(), board_->IsCameraFlipped(),
                                 board_->CameraSensorName());
            disp->SetBacklightState(static_cast<uint8_t>(board_->GetBrightness()), false);
            disp->SetVolumePct(
                board_->GetAudioCodec() ? board_->GetAudioCodec()->OutputVolume() : 65);
        }

        wifi_.LoadSettings(&settings_);
        device_id_ = wifi_.GetDeviceStableId();
        ESP_LOGI(kTag, "Device ID: %s | Board: %s | FullDuplex: %d",
                 device_id_.c_str(), board_->ModelName(),
                 board_->SupportsFullDuplex() ? 1 : 0);

        bool confirm_dt = false;
#ifdef CONFIG_HM_S2S_ECHO_GATE_CONFIRM_DT
        confirm_dt = true;
#endif
        hm::AudioPipeline::Callbacks acb;
        acb.on_audio_chunk = [this](const int16_t* pcm, size_t samples, bool vad_speech,
                                    std::optional<bool> echo_gated) {
            if (!client_.IsConnected()) return;
            std::string line = hm::EncodeAudioChunkFrame(
                device_id_, NowEpochMs(), client_.NextSeq(), pcm, samples, 16000, 1, "mono",
                vad_speech, echo_gated);
            client_.EnqueueAudioLine(std::move(line));
        };
        acb.on_wake_detected = [this](float rms_dbfs, uint64_t lag_ms, float snr_db) {
            HandleWakeDetected(rms_dbfs, lag_ms, snr_db);
        };
        acb.on_play_receipt = [this](const std::string& tid, const std::string& stage) {
            if (!client_.IsConnected()) return;
            client_.EnqueueControlLine(hm::EncodePlayReceiptFrame(tid, stage, NowEpochMs()));
        };
        acb.on_play_finished = [this](const std::string& tid, uint64_t played_ms) {
            if (!client_.IsConnected()) return;
            client_.EnqueueControlLine(
                hm::EncodePlayFinishedFrame(device_id_, tid, played_ms, NowEpochMs()));
        };
        acb.on_stop_receipt = [this](const std::string& tid, uint64_t played_ms) {
            if (!client_.IsConnected()) return;
            client_.EnqueueControlLine(
                hm::EncodeStopReceiptFrame(tid, "device_confirmed", played_ms));
        };
        acb.on_echo_health_changed = [this](hm::EchoHealthState health, uint64_t degraded_ms) {
            if (!client_.IsConnected()) return;
            client_.EnqueueControlLine(hm::EncodeEchoHealthFrame(
                device_id_, hm::EchoHealthToString(health), degraded_ms));
        };
        acb.on_audio_levels = [this](const std::array<uint8_t, 8>& bands, uint8_t overall_energy,
                                     bool from_playback) {
            if (auto* disp = board_->GetDisplay(); disp != nullptr) {
                disp->SetAudioLevels(bands, overall_energy, from_playback);
            }
        };

        audio_ = std::make_unique<hm::AudioPipeline>(board_->GetAudioCodec(), sr_models,
                                                     confirm_dt, std::move(acb));
        audio_->Start();
        ESP_LOGI(kTag, "Boot heap: internal=%lu KB (min=%lu KB), psram=%lu KB (min=%lu KB)",
                 static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 static_cast<unsigned long>(
                     heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
                 static_cast<unsigned long>(
                     heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM) / 1024));

        wifi_.StartStaOrPortal(settings_, [this](bool up) {
            UiLog::GetInstance().Add(up ? UiLogLevel::kInfo : UiLogLevel::kWarn,
                                     UiLogSource::kNet, "WIFI", up ? "Wi-Fi 已连接" : "Wi-Fi 断开");
            if (!up) {
                client_.Disconnect();
            }
            // Never call UpdateLinkVisual() / DisplayLockGuard(2000 ms) inside the
            // 4 KiB sys_evt callback; coalesce asynchronously onto the main loop (P2-1).
            RequestLinkVisualRefresh();
        });

        // Generous 12 KiB stack so eager PNG (lodepng) & Baseline JPEG (tjpgd) decoding
        // inside HandleCoreFrame has ample headroom without risking stack overflow.
        xTaskCreatePinnedToCore(NorthboundTaskEntry, "hm_nb", 12288, this, 4, nullptr, 0);

        // Confirm OTA image validity once core subsystems are up so bootloader rollback
        // is cancelled after a healthy OTA boot (clean no-op on non-pending/serial boots).
        ConfirmOtaAppValidIfPending();

        if (board_->GetDisplay() != nullptr) {
            weather_fetcher_.Start(
                [this]() { return wifi_.IsConnected(); },
                [this](const hm::WeatherData& wd) {
                    if (auto* d = board_->GetDisplay(); d != nullptr) {
                        d->SetWeather(wd);
                    }
                });
        }

        // Main loop: process queued button/touch actions immediately (off esp_timer & LVGL)
        // and push 1 Hz telemetry snapshots to DisplayInterface.
        int64_t last_tel_ms = 0;
        while (true) {
            UiActionEvent ev = {};
            if (action_queue_ != nullptr &&
                xQueueReceive(action_queue_, &ev, pdMS_TO_TICKS(250)) == pdTRUE) {
                switch (ev.kind) {
                    case UiActionKind::kActionPress:
                        board_->NotifyUserActivity();
                        HandleActionPress();
                        break;
                    case UiActionKind::kMuteToggle:
                        board_->NotifyUserActivity();
                        HandleLocalMuteToggle();
                        break;
                    case UiActionKind::kVolumeStep:
                        board_->NotifyUserActivity();
                        HandleLocalVolumeStep(ev.arg);
                        break;
                    case UiActionKind::kBrightnessCycle:
                        board_->CycleBrightness();
                        break;
                    case UiActionKind::kFactoryReset:
                        hm::PerformFactoryResetAndReboot();
                        break;
                    case UiActionKind::kCameraCapturePress:
                        board_->NotifyUserActivity();
                        HandleLocalCameraCapturePress();
                        break;
                    case UiActionKind::kUserActivity:
                    case UiActionKind::kRefreshLinkVisual:
                    case UiActionKind::kPersistRotation:
                    case UiActionKind::kPersistPage:
                    case UiActionKind::kPersistBrightness:
                    case UiActionKind::kPersistCameraFlip:
                        // Drained below via lossless coalescing mailboxes.
                        break;
                }
            }
            const int pending_rot =
                pending_rotation_persist_.exchange(-1, std::memory_order_acq_rel);
            if (pending_rot >= 0) {
                board_->PersistRotation(pending_rot != 0);
            }
            const int pending_page =
                pending_page_persist_.exchange(-1, std::memory_order_acq_rel);
            if (pending_page >= 0) {
                board_->PersistPage(static_cast<uint8_t>(pending_page));
            }
            const int pending_bl =
                pending_brightness_persist_.exchange(-1, std::memory_order_acq_rel);
            if (pending_bl >= 0) {
                board_->PersistBrightness(static_cast<uint8_t>(pending_bl));
            }
            const int pending_flip =
                pending_cam_flip_persist_.exchange(-1, std::memory_order_acq_rel);
            if (pending_flip >= 0) {
                const bool flipped = (pending_flip != 0);
                board_->SetCameraFlipped(flipped);
                board_->PersistCameraFlip(flipped);
                if (auto* disp = board_->GetDisplay(); disp != nullptr) {
                    disp->SetCameraState(board_->HasCamera(), board_->IsCameraFlipped(),
                                         board_->CameraSensorName());
                }
            }
            if (pending_user_activity_.exchange(false, std::memory_order_acq_rel)) {
                board_->NotifyUserActivity();
            }
            if (pending_link_visual_refresh_.exchange(false, std::memory_order_acq_rel)) {
                UpdateLinkVisual();
            }
            wifi_.PollPendingPortal();

            const int64_t now_ms = esp_timer_get_time() / 1000;
            if (now_ms - last_tel_ms >= 1000) {
                last_tel_ms = now_ms;
                board_->TickPowerPolicy();
                if (auto* disp = board_->GetDisplay(); disp != nullptr) {
                    hm::DisplayTelemetry tel;
                    tel.wifi_rssi = wifi_.GetRssi();
                    tel.free_sram_kb =
                        static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
                    tel.free_psram_kb =
                        static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
                    tel.uplink_chunks = audio_->UplinkChunkCount();
                    tel.playback_chunks = audio_->PlaybackChunkCount();
                    tel.volume_pct =
                        board_->GetAudioCodec() ? board_->GetAudioCodec()->OutputVolume() : 65;
                    tel.full_duplex = audio_->IsFullDuplex();
                    tel.has_battery = board_->HasBattery();
                    tel.battery_pct = board_->GetBatteryLevel();
                    tel.charging = board_->IsCharging();
                    tel.camera_ready = board_->HasCamera();
                    tel.camera_flipped = board_->IsCameraFlipped();
                    tel.brightness_pct = static_cast<uint8_t>(std::clamp(board_->GetBrightness(), 0, 100));
                    disp->SetTelemetry(tel);
                }
            }
        }
    }

private:
    enum class UiActionKind : uint8_t {
        kActionPress = 0,
        kMuteToggle,
        kVolumeStep,
        kBrightnessCycle,
        kFactoryReset,
        kPersistRotation,
        kCameraCapturePress,
        kUserActivity,
        kPersistPage,
        kPersistBrightness,
        kPersistCameraFlip,
        kRefreshLinkVisual,
    };

    struct UiActionEvent {
        UiActionKind kind;
        int arg;
    };

    struct CameraCaptureRequest {
        char task_id[64];
        uint32_t max_width;
        uint8_t quality;
        bool is_local_trigger;
    };

    void EnqueueAction(UiActionKind kind, int arg) {
        if (action_queue_ == nullptr) return;
        UiActionEvent ev{kind, arg};
        xQueueSend(action_queue_, &ev, 0);
    }

    void NotifyActivityAsync() {
        if (!pending_user_activity_.exchange(true, std::memory_order_acq_rel)) {
            EnqueueAction(UiActionKind::kUserActivity, 0);
        }
    }

    void RequestLinkVisualRefresh() {
        if (!pending_link_visual_refresh_.exchange(true, std::memory_order_acq_rel)) {
            EnqueueAction(UiActionKind::kRefreshLinkVisual, 0);
        }
    }

    static void CameraTaskEntry(void* arg) {
        static_cast<GatewayApp*>(arg)->RunCameraCaptureLoop();
        vTaskDelete(nullptr);
    }

    static void NorthboundTaskEntry(void* arg) {
        static_cast<GatewayApp*>(arg)->RunNorthboundLoop();
        vTaskDelete(nullptr);
    }

    hm::HelloDeviceDescriptor BuildDescriptor() const {
        hm::HelloDeviceDescriptor d;
        d.stable_id = device_id_;
        d.model = board_->ModelName();
        d.firmware = hm::GatewayVersion();
        d.capabilities = board_->Capabilities();
        d.audio_profile = board_->AudioProfile();
        d.wifi_ssid = wifi_.GetConnectedSsid();
        return d;
    }

    hm::DuplexState CurrentDuplexState() const {
        hm::DuplexState ds;
        const bool can_full = board_->SupportsFullDuplex();
        const bool is_full = audio_ && audio_->IsFullDuplex();
        const bool req_full = requested_full_duplex_.load(std::memory_order_acquire);
        ds.capability = can_full ? "full" : "half";
        ds.requested = req_full ? "full" : "half";
        ds.negotiated = is_full ? "full" : "half";
        ds.effective = is_full ? "full" : "half";
        return ds;
    }

    hm::AecState CurrentAecState() const {
        hm::AecState a;
        if (board_->SupportsFullDuplex()) {
            a.owner = "device";
            a.reference = "available";
        } else {
            a.owner = "none";
            a.reference = "none";
        }
        return a;
    }

    void UpdateLinkVisual() {
        if (auto* disp = board_->GetDisplay(); disp != nullptr) {
            disp->SetLinkVisual(hm::ResolveServerLinkVisual(
                wifi_.IsConnected(), client_.IsConnected(), core_discovered_.load()));
        }
    }

    void SendInitialReports() {
        // Hello already registers the device online in hm-core; send only the
        // 6 post-HelloAck status reports (no duplicate DeviceStatus(online=true)).
        client_.SendLine(
            hm::EncodeModeReportFrame(device_id_, CurrentDuplexState(), CurrentAecState()));
        client_.SendLine(hm::EncodeMuteStateFrame(device_id_, NowEpochMs(), client_.NextSeq(),
                                                  audio_->IsMuted(), "boot", std::nullopt));
        const double vol = board_->GetAudioCodec()
                               ? static_cast<double>(board_->GetAudioCodec()->OutputVolume()) / 100.0
                               : 0.65;
        client_.SendLine(hm::EncodeVolumeReceiptFrame("boot", device_id_, vol));
        client_.SendLine(hm::EncodeKwsReportFrame(
            device_id_, audio_->HasWakeNet() ? "running" : "down",
            audio_->HasWakeNet() ? "esp_sr_wakenet9" : "no_srmodels",
            wake_detections_.load(), 0));
        client_.SendLine(hm::EncodeEchoHealthFrame(
            device_id_, hm::EchoHealthToString(audio_->CurrentEchoHealth()),
            audio_->EchoDegradedMs()));
        client_.SendLine(hm::EncodeMicReportFrame(device_id_, audio_->IsMicStreaming()));

        if (auto* disp = board_->GetDisplay(); disp != nullptr) {
            disp->SetMuteState(audio_->IsMuted(), true);
        }
    }

    uint64_t NowEpochMs() const {
        return clock_sync_.NowEpochMs(esp_timer_get_time() / 1000);
    }

    void HandleWakeDetected(float rms_dbfs, uint64_t lag_ms, float snr_db) {
        NotifyActivityAsync();
        if (!client_.IsConnected()) return;
        wake_detections_.fetch_add(1, std::memory_order_relaxed);
        UiLog::GetInstance().Add(UiLogLevel::kInfo, UiLogSource::kWake, "WAKE",
                                 "唤醒: %s", settings_.wake_keyword.c_str());

        // Decision A3: emit Keyword by default, with NVS/Kconfig fallback to Wake.
        // Enqueue via non-blocking control TX queue so Wi-Fi stalls never freeze hm_afe.
        if (settings_.wake_mode == "wake") {
            client_.EnqueueControlLine(
                hm::EncodeWakeFrame(device_id_, NowEpochMs(), client_.NextSeq()));
        } else {
            client_.EnqueueControlLine(hm::EncodeKeywordFrame(
                device_id_, NowEpochMs(), client_.NextSeq(), settings_.wake_keyword, false,
                rms_dbfs, lag_ms, snr_db, std::string("wake")));
        }
    }

    void HandleActionPress() {
        if (!wifi_.IsConnected() && wifi_.GetConnectedSsid().empty()) {
            wifi_.EnterConfigPortal();
            return;
        }
        if (!client_.IsConnected()) return;
        // If full-duplex S2S is active, flush local DAC immediately before sending action_press.
        if (audio_->IsFullDuplex()) {
            audio_->StopPlay("", true);
        }
        client_.EnqueueControlLine(
            hm::EncodeButtonFrame(device_id_, NowEpochMs(), client_.NextSeq(), "action_press"));
        UiLog::GetInstance().Add(UiLogLevel::kInfo, UiLogSource::kState, "BTN", "按键触发");
    }

    void HandleLocalMuteToggle() {
        const bool next = !audio_->IsMuted();
        audio_->SetMuted(next);
        if (auto* disp = board_->GetDisplay(); disp != nullptr) {
            disp->SetMuteState(next, client_.IsConnected());
        }
        UiLog::GetInstance().Add(UiLogLevel::kInfo, UiLogSource::kMute, "MUTE",
                                 next ? "已静音" : "已取消静音");
        if (client_.IsConnected()) {
            // Physical/touch toggle MUST carry task_id = null (never settle a Core MuteSet waiter).
            client_.EnqueueControlLine(hm::EncodeMuteStateFrame(
                device_id_, NowEpochMs(), client_.NextSeq(), next, "touch", std::nullopt));
        }
    }

    void HandleLocalVolumeStep(int delta) {
        auto* codec = board_->GetAudioCodec();
        if (codec == nullptr) return;
        const int next = std::clamp(codec->OutputVolume() + delta, 0, 100);
        codec->SetOutputVolume(next);
        const int effective = codec->OutputVolume();
        if (auto* disp = board_->GetDisplay(); disp != nullptr) {
            disp->SetVolumePct(effective);
            disp->ShowNotification("音量 " + std::to_string(effective));
        }
        if (client_.IsConnected()) {
            client_.EnqueueControlLine(hm::EncodeVolumeReceiptFrame(
                "local_key", device_id_, static_cast<double>(effective) / 100.0));
        }
    }

    void HandleLocalCameraCapturePress() {
        auto* disp = board_->GetDisplay();
        if (!board_->HasCamera() || cam_queue_ == nullptr) {
            if (disp != nullptr) {
                disp->ShowShutterPreviewNotice("未检测到摄像头", 1500);
            }
            return;
        }
        CameraCaptureRequest req = {};
        req.max_width = hm::kCameraDefaultMaxWidth;
        req.quality = hm::kCameraDefaultQuality;
        req.is_local_trigger = true;
        if (xQueueSend(cam_queue_, &req, 0) != pdTRUE) {
            if (disp != nullptr) {
                disp->ShowShutterPreviewNotice("摄像头忙，请稍候", 1200);
            }
        }
    }

    void RunCameraCaptureLoop() {
        CameraCaptureRequest req = {};
        while (cam_queue_ != nullptr &&
               xQueueReceive(cam_queue_, &req, portMAX_DELAY) == pdTRUE) {
            NotifyActivityAsync();
            auto* disp = board_->GetDisplay();
            if (disp != nullptr) {
                disp->ShowShutterPreviewNotice("📷 咔嚓！正在拍照...", 1500);
            }

            std::vector<uint8_t> jpeg;
            uint16_t w = 0;
            uint16_t h = 0;
            std::string cap_err;
            bool ok =
                board_->CaptureCameraJpeg(req.max_width, req.quality, &jpeg, &w, &h, &cap_err);
            if (ok) {
                if (jpeg.size() > hm::kCameraMaxJpegBytes) {
                    ok = false;
                    cap_err = "camera_frame_too_large";
                } else {
                    const hm::ValidatedImage meta =
                        hm::ValidateDisplayImage(jpeg.data(), jpeg.size(), 2048, 2048);
                    if (!meta.ok || meta.format != hm::ImageFormat::kJpegBaseline ||
                        meta.width == 0 || meta.height == 0) {
                        ok = false;
                        cap_err = meta.error ? meta.error : "camera_invalid_jpeg";
                    } else {
                        w = static_cast<uint16_t>(meta.width);
                        h = static_cast<uint16_t>(meta.height);
                    }
                }
            }

            if (ok) {
                if (disp != nullptr) {
                    disp->ShowShutterPreview(jpeg.data(), jpeg.size(), 1500);
                }
                UiLog::GetInstance().Add(UiLogLevel::kInfo, UiLogSource::kMedia, "CAM",
                                         "%ux%u (%uKB)", static_cast<unsigned>(w),
                                         static_cast<unsigned>(h),
                                         static_cast<unsigned>(jpeg.size() / 1024));
            } else {
                if (disp != nullptr) {
                    disp->ShowShutterPreviewNotice("拍照失败: " + cap_err, 1500);
                }
                UiLog::GetInstance().Add(UiLogLevel::kWarn, UiLogSource::kMedia, "CAM",
                                         "拍照失败: %s", cap_err.c_str());
            }

            if (!req.is_local_trigger && client_.IsConnected()) {
                if (ok) {
                    client_.EnqueueControlLine(hm::EncodeCameraFrame(
                        req.task_id, device_id_, w, h, jpeg.data(), jpeg.size(), NowEpochMs(),
                        std::nullopt));
                } else {
                    client_.EnqueueControlLine(hm::EncodeCameraFrame(
                        req.task_id, device_id_, 0, 0, nullptr, 0, NowEpochMs(),
                        cap_err.empty() ? std::string("camera_capture_failed") : cap_err));
                }
            } else if (req.is_local_trigger && ok && client_.IsConnected()) {
                client_.EnqueueControlLine(hm::EncodeButtonFrame(
                    device_id_, NowEpochMs(), client_.NextSeq(), "camera_snap"));
            }

            // Never persist captured photos: release RAM immediately.
            jpeg.clear();
            jpeg.shrink_to_fit();
        }
    }

    void HandleCoreFrame(const hm::CoreFrame& f) {
        auto* disp = board_->GetDisplay();
        switch (f.type) {
            case hm::CoreFrameType::kPlayBegin: {
                const hm::AudioChannel ch = hm::ParseAudioChannel(f.channel);
                if (!hm::IsSupportedPlaybackAudioFormat(f.audio.format, true)) {
                    ESP_LOGW(kTag, "Rejecting PlayBegin %s: unsupported format '%s'",
                             f.task_id.c_str(), f.audio.format.c_str());
                    client_.SendLine(hm::EncodePlayReceiptFrame(
                        f.task_id, "failed", NowEpochMs(),
                        "unsupported_audio_format:" + f.audio.format));
                    break;
                }
                if (f.audio.channels > 2 || f.audio.sample_rate > 96000) {
                    ESP_LOGW(kTag, "Rejecting PlayBegin %s: unsupported params %lu Hz %u ch",
                             f.task_id.c_str(), static_cast<unsigned long>(f.audio.sample_rate),
                             static_cast<unsigned>(f.audio.channels));
                    client_.SendLine(hm::EncodePlayReceiptFrame(
                        f.task_id, "failed", NowEpochMs(), "unsupported_audio_params"));
                    break;
                }
                if (disp && !f.text.empty()) {
                    disp->SetSubtitle(f.text);
                    UiLog::GetInstance().Add(UiLogLevel::kInfo, UiLogSource::kTts, "TTS",
                                             "%s", f.text.c_str());
                }
                audio_->BeginStreamPlay(f.task_id, f.audio.sample_rate, f.audio.channels, ch);
                break;
            }

            case hm::CoreFrameType::kPlayChunk:
                audio_->PushStreamChunk(f.task_id, f.seq, f.audio_b64);
                break;

            case hm::CoreFrameType::kPlayEnd:
                audio_->EndStreamPlay(f.task_id);
                break;

            case hm::CoreFrameType::kPlay: {
                const hm::AudioChannel ch = hm::ParseAudioChannel(f.channel);
                if (!hm::IsSupportedPlaybackAudioFormat(f.audio.format, false)) {
                    ESP_LOGW(kTag, "Rejecting Play %s: unsupported format '%s'",
                             f.task_id.c_str(), f.audio.format.c_str());
                    client_.SendLine(hm::EncodePlayReceiptFrame(
                        f.task_id, "failed", NowEpochMs(),
                        "unsupported_audio_format:" + f.audio.format));
                    break;
                }
                std::string play_err;
                if (!audio_->PlayWholeAudio(f.task_id, f.audio.format, f.audio.sample_rate,
                                            f.audio.channels, f.audio_b64, &play_err, ch)) {
                    client_.SendLine(hm::EncodePlayReceiptFrame(
                        f.task_id, "failed", NowEpochMs(),
                        play_err.empty() ? "invalid_audio_payload" : play_err));
                    break;
                }
                if (disp && !f.text.empty()) {
                    disp->SetSubtitle(f.text);
                }
                break;
            }

            case hm::CoreFrameType::kStop:
                audio_->StopPlay(f.task_id, f.flush);
                break;

            case hm::CoreFrameType::kVolumeSet: {
                auto* codec = board_->GetAudioCodec();
                const double linear = (f.volume_unit == "percent")
                                          ? (f.volume_value / 100.0)
                                          : f.volume_value;
                int pct = static_cast<int>(std::lround(std::clamp(linear, 0.0, 1.0) * 100.0));
                if (codec != nullptr) {
                    codec->SetOutputVolume(pct);
                    pct = codec->OutputVolume();
                }
                if (disp != nullptr) {
                    disp->SetVolumePct(pct);
                }
                client_.SendLine(hm::EncodeVolumeReceiptFrame(
                    f.task_id, device_id_, static_cast<double>(pct) / 100.0));
                break;
            }

            case hm::CoreFrameType::kMuteSet:
                audio_->SetMuted(f.muted);
                if (disp) disp->SetMuteState(f.muted, true);
                // Echo exact MuteSet.task_id on core_set so Core's waiter resolves cleanly.
                client_.SendLine(hm::EncodeMuteStateFrame(device_id_, NowEpochMs(),
                                                          client_.NextSeq(), f.muted, "core_set",
                                                          f.task_id));
                break;

            case hm::CoreFrameType::kModeSet: {
                const bool want_full = (f.duplex_requested == "full");
                requested_full_duplex_.store(want_full, std::memory_order_release);
                const bool grant_full = want_full && board_->SupportsFullDuplex();
                audio_->SetFullDuplex(grant_full);
                // Do not clobber mic_streaming_ here: RunFetchLoop streams whenever
                // full_duplex_ OR mic_streaming_ is active, so leaving full_duplex_
                // immediately stops S2S uplink without leaking continuous chunks in half mode.
                // Reply within 3 s with honest negotiated/effective duplex + AEC truth.
                client_.SendLine(hm::EncodeModeReportFrame(
                    device_id_, CurrentDuplexState(), CurrentAecState()));
                UiLog::GetInstance().Add(UiLogLevel::kInfo, UiLogSource::kState, "MODE",
                                         grant_full ? "全双工 S2S" : "半双工");
                break;
            }

            case hm::CoreFrameType::kMicSession: {
                const bool start = (f.mic_action == "start");
                audio_->SetMicStreaming(start);
                client_.SendLine(hm::EncodeMicReportFrame(device_id_, start));
                break;
            }

            case hm::CoreFrameType::kAssistantState:
                if (disp) disp->SetAssistantState(f.assistant_state);
                break;

            case hm::CoreFrameType::kTimeSet: {
                const uint64_t adjusted_ms = clock_sync_.ApplyTimeSet(
                    f.ts_ms, esp_timer_get_time() / 1000, client_.LastHandshakeRttMs());
                if (adjusted_ms > 0) {
                    struct timeval tv = {};
                    tv.tv_sec = static_cast<time_t>(adjusted_ms / 1000ULL);
                    tv.tv_usec = static_cast<suseconds_t>((adjusted_ms % 1000ULL) * 1000ULL);
                    settimeofday(&tv, nullptr);
                    if (disp) disp->SetTimeMs(adjusted_ms);
                }
                break;
            }

            case hm::CoreFrameType::kWeatherSet: {
                if (f.weather_valid) {
                    weather_fetcher_.NotifyCoreWeatherReceived();
                    hm::WeatherData wd;
                    wd.valid = true;
                    wd.temp_c = f.weather_temp_c;
                    wd.wmo_code = f.weather_code;
                    wd.kind = hm::ClassifyWmoWeather(f.weather_code);
                    wd.from_core = true;
                    if (disp) disp->SetWeather(wd);
                }
                break;
            }

            case hm::CoreFrameType::kDisplayImage: {
                if (disp && disp->SupportsDisplayImage()) {
                    std::vector<uint8_t> raw;
                    if (hm::Base64Decode(f.image_b64, &raw)) {
                        if (disp->ShowDisplayImage(raw.data(), raw.size(), f.duration_ms)) {
                            UiLog::GetInstance().Add(UiLogLevel::kInfo, UiLogSource::kMedia,
                                                     "IMG", "%ux%u (%uKB)",
                                                     static_cast<unsigned>(f.image_width),
                                                     static_cast<unsigned>(f.image_height),
                                                     static_cast<unsigned>(raw.size() / 1024));
                        }
                    }
                }
                break;
            }

            case hm::CoreFrameType::kDismissImage:
                if (disp) disp->DismissDisplayImage();
                break;

            case hm::CoreFrameType::kCameraCapture: {
                if (!board_->HasCamera() || cam_queue_ == nullptr) {
                    client_.EnqueueControlLine(hm::EncodeCameraFrame(
                        f.task_id, device_id_, 0, 0, nullptr, 0, NowEpochMs(),
                        std::string("camera_not_available")));
                    break;
                }
                CameraCaptureRequest req = {};
                std::snprintf(req.task_id, sizeof(req.task_id), "%s", f.task_id.c_str());
                req.max_width = f.max_width;
                req.quality = f.quality;
                req.is_local_trigger = false;
                if (xQueueSend(cam_queue_, &req, 0) != pdTRUE) {
                    client_.EnqueueControlLine(hm::EncodeCameraFrame(
                        f.task_id, device_id_, 0, 0, nullptr, 0, NowEpochMs(),
                        std::string("camera_busy")));
                }
                break;
            }

            case hm::CoreFrameType::kUnknown:
            default:
                break;
        }
    }

    void RunNorthboundLoop() {
        std::vector<std::string> unauthorized_hosts;
        while (true) {
            if (!wifi_.IsConnected()) {
                vTaskDelay(pdMS_TO_TICKS(500));
                continue;
            }

            std::vector<hm::DiscoveredCore> targets;
            if (!settings_.core_host.empty()) {
                hm::DiscoveredCore pinned;
                pinned.host_ip = settings_.core_host;
                pinned.gateway_port = settings_.core_port;
                targets.push_back(std::move(pinned));
            } else {
                if (hm::DiscoverCoresOnLan(CONFIG_HM_DISCOVERY_UDP_PORT, 2000,
                                           !settings_.auth_token.empty(), &targets) &&
                    !targets.empty()) {
                    if (!unauthorized_hosts.empty()) {
                        targets = hm::RankCoreCandidatesWithExclusions(
                            std::move(targets), !settings_.auth_token.empty(), unauthorized_hosts);
                    }
                    core_discovered_.store(true);
                    UpdateLinkVisual();
                    UiLog::GetInstance().Add(UiLogLevel::kInfo, UiLogSource::kNet, "DISC",
                                             "发现 %u 个 Core，首选 %s",
                                             static_cast<unsigned>(targets.size()),
                                             targets.front().host_ip.c_str());
                } else {
                    core_discovered_.store(false);
                    UpdateLinkVisual();
                    vTaskDelay(pdMS_TO_TICKS(2000));
                    continue;
                }
            }

            bool any_connected = false;
            bool any_rejected = false;
            for (const auto& target : targets) {
                if (!wifi_.IsConnected()) {
                    break;
                }
                bool rejected = false;
                bool rejected_unauth = false;
                hm::NorthboundClient::Callbacks cbs;
                cbs.on_connected = [this](uint64_t /*gen*/) {
                    core_discovered_.store(true);
                    UpdateLinkVisual();
                    SendInitialReports();
                    UiLog::GetInstance().Add(UiLogLevel::kInfo, UiLogSource::kNet, "CORE",
                                             "已连接 Core");
                };
                cbs.on_disconnected = [this](const std::string& reason) {
                    requested_full_duplex_.store(false, std::memory_order_release);
                    audio_->ResetOnDisconnect();
                    clock_sync_.Reset();
                    UpdateLinkVisual();
                    UiLog::GetInstance().Add(UiLogLevel::kWarn, UiLogSource::kNet, "CORE",
                                             "断开: %s", reason.c_str());
                };
                cbs.on_rejected = [this, &rejected, &rejected_unauth](const std::string& reason) {
                    rejected = true;
                    UpdateLinkVisual();
                    if (reason == "unauthorized") {
                        rejected_unauth = true;
                        UiLog::GetInstance().Add(UiLogLevel::kWarn, UiLogSource::kNet, "CORE",
                                                 "未授权，尝试下一 Core 或配置令牌");
                    } else {
                        UiLog::GetInstance().Add(UiLogLevel::kWarn, UiLogSource::kNet, "CORE",
                                                 "连接被拒: %s", reason.c_str());
                    }
                };
                cbs.on_frame = [this](const hm::CoreFrame& frame) { HandleCoreFrame(frame); };
                cbs.build_keepalive_frame = [this]() {
                    return hm::EncodeEchoHealthFrame(
                        device_id_, hm::EchoHealthToString(audio_->CurrentEchoHealth()),
                        audio_->EchoDegradedMs());
                };

                const std::optional<uint32_t> aec_tail =
                    board_->SupportsFullDuplex() ? std::optional<uint32_t>(120) : std::nullopt;
                client_.Configure(BuildDescriptor(), aec_tail, settings_.auth_token,
                                  cbs, kEsp32ProfileVersion);
                bool ok = client_.ConnectAndRun(target.host_ip, target.gateway_port);
                if (!ok && wifi_.IsConnected() &&
                    hm::ShouldRetryWithoutAuthToken(target, !settings_.auth_token.empty(),
                                                    rejected_unauth)) {
                    // hm-core only grants lan_gateway_exempt when Hello omits auth_token.
                    rejected = false;
                    rejected_unauth = false;
                    UiLog::GetInstance().Add(UiLogLevel::kInfo, UiLogSource::kNet, "CORE",
                                             "尝试局域网免密重试 %s", target.host_ip.c_str());
                    client_.Configure(BuildDescriptor(), aec_tail, "", std::move(cbs),
                                      kEsp32ProfileVersion);
                    ok = client_.ConnectAndRun(target.host_ip, target.gateway_port);
                }
                if (ok) {
                    any_connected = true;
                    break;
                }
                if (rejected_unauth &&
                    std::find(unauthorized_hosts.begin(), unauthorized_hosts.end(),
                              target.host_ip) == unauthorized_hosts.end()) {
                    if (unauthorized_hosts.size() >= 8) {
                        unauthorized_hosts.erase(unauthorized_hosts.begin());
                    }
                    unauthorized_hosts.push_back(target.host_ip);
                }
                if (rejected) {
                    any_rejected = true;
                }
            }

            if (!any_connected && !unauthorized_hosts.empty()) {
                // If every candidate failed in this round, allow retrying unauthorized hosts next cycle.
                unauthorized_hosts.clear();
            }

            vTaskDelay(pdMS_TO_TICKS((!any_connected && any_rejected) ? 6000 : 2000));
        }
    }

    hm::AssetsPartition assets_;
    std::unique_ptr<hm::Board> board_;
    std::unique_ptr<hm::AudioPipeline> audio_;
    hm::WifiProvisioning wifi_;
    hm::WeatherFetcher weather_fetcher_;
    hm::NorthboundClient client_;
    hm::WallClockSync clock_sync_;
    hm::GatewaySettings settings_;
    std::string device_id_;
    QueueHandle_t action_queue_ = nullptr;
    QueueHandle_t cam_queue_ = nullptr;
    std::atomic<int> pending_rotation_persist_{-1};
    std::atomic<int> pending_page_persist_{-1};
    std::atomic<int> pending_brightness_persist_{-1};
    std::atomic<int> pending_cam_flip_persist_{-1};
    std::atomic<bool> pending_user_activity_{false};
    std::atomic<bool> pending_link_visual_refresh_{false};
    std::atomic<bool> requested_full_duplex_{false};
    std::atomic<bool> core_discovered_{false};
    std::atomic<uint64_t> wake_detections_{0};
};

}  // namespace

extern "C" void app_main(void) {
    static GatewayApp app;
    app.Run();
}
