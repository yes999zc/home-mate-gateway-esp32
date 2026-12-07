// SPDX-License-Identifier: AGPL-3.0-only
// Lightweight Wi-Fi STA + SoftAP provisioning portal (no 78/esp-wifi-connect).
// Stores Wi-Fi SSID/PSK plus optional hm-core host/port/token/wake_mode in NVS.

#ifndef HM_NET_WIFI_PROVISIONING_H_
#define HM_NET_WIFI_PROVISIONING_H_

#include <atomic>
#include <cstdint>
#include <esp_event.h>
#include <esp_http_server.h>
#include <esp_timer.h>
#include <functional>
#include <mutex>
#include <string>

namespace hm {

struct GatewaySettings {
    std::string wifi_ssid;
    std::string wifi_psk;
    std::string core_host;      // empty -> auto-discover via UDP :8933
    uint16_t core_port = 8932;
    std::string auth_token;
    std::string wake_mode;      // "keyword" (default) | "wake"
    std::string wake_keyword;   // default from CONFIG_HM_WAKE_KEYWORD
};

class WifiProvisioning {
public:
    WifiProvisioning() = default;
    ~WifiProvisioning();

    bool LoadSettings(GatewaySettings* out);
    bool SaveSettings(const GatewaySettings& cfg);

    // Connect to stored STA network. If no SSID or connection fails after retries,
    // starts SoftAP ("HomeMate-Setup-XXXX") with a clean web provisioning page.
    bool StartStaOrPortal(const GatewaySettings& cfg, std::function<void(bool)> on_link_changed);

    // Explicitly switch into SoftAP provisioning mode (e.g. triggered from BOOT key).
    void EnterConfigPortal();

    // Invoked periodically from the main task (outside sys_evt) to start SoftAP
    // if STA retries were exhausted.
    void PollPendingPortal();

    bool IsConnected() const { return connected_.load(std::memory_order_acquire); }
    int GetRssi() const;
    std::string GetConnectedSsid() const;
    std::string GetDeviceStableId() const;

private:
    static void WifiEventHandler(void* arg, esp_event_base_t base, int32_t id, void* data);
    static void ReconnectTimerCb(void* arg);
    void ScheduleReconnect(uint32_t delay_ms);
    void StartPortalHttpServer();
    void StopPortalHttpServer();

    static esp_err_t PortalGetHandler(httpd_req_t* req);
    static esp_err_t PortalPostHandler(httpd_req_t* req);

    std::atomic<bool> initialized_{false};
    std::atomic<bool> connected_{false};
    std::atomic<bool> ever_connected_{false};
    std::atomic<bool> portal_active_{false};
    std::atomic<bool> portal_requested_{false};
    std::atomic<uint32_t> ap_client_count_{0};
    std::atomic<int64_t> portal_last_activity_us_{0};
    std::atomic<int> retry_count_{0};
    std::atomic<uint32_t> reconnect_backoff_attempt_{0};
    mutable std::mutex timer_mutex_;
    esp_timer_handle_t reconnect_timer_ = nullptr;
    esp_event_handler_instance_t wifi_event_instance_ = nullptr;
    esp_event_handler_instance_t ip_event_instance_ = nullptr;
    httpd_handle_t httpd_ = nullptr;
    std::function<void(bool)> on_link_changed_;
    mutable std::mutex cfg_mutex_;
    GatewaySettings active_cfg_;
};

}  // namespace hm

#endif  // HM_NET_WIFI_PROVISIONING_H_
