// SPDX-License-Identifier: AGPL-3.0-only
// Lightweight Wi-Fi STA + SoftAP provisioning portal (zero external Wi-Fi bloat).

#include "net/wifi_provisioning.h"

#include "net/provisioning_parse.h"
#include "net/wifi_reconnect_backoff.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <nvs.h>
#include <nvs_flash.h>

namespace hm {

namespace {
constexpr const char* kTag = "HM_WIFI";
constexpr const char* kNvsNs = "hm_gw";
constexpr int kMaxStaRetries = kMaxStaInitialRetries;
constexpr size_t kMaxPortalBodyBytes = 2048;

std::string ReadNvsString(nvs_handle_t h, const char* key, const char* def = "") {
    size_t len = 0;
    if (nvs_get_str(h, key, nullptr, &len) != ESP_OK || len == 0) {
        return def;
    }
    std::string out(len, '\0');
    if (nvs_get_str(h, key, out.data(), &len) != ESP_OK) {
        return def;
    }
    if (!out.empty() && out.back() == '\0') {
        out.pop_back();
    }
    return out;
}

constexpr const char* kPortalHtml =
    "<!DOCTYPE html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>Home Mate ESP32 Setup</title>"
    "<style>body{font-family:sans-serif;max-width:420px;margin:24px auto;padding:0 16px;"
    "background:#f2eee1;color:#202b2d}input,select,button{width:100%;padding:10px;"
    "margin:6px 0 14px;box-sizing:border-box}button{background:#202b2d;color:#f2eee1;border:0}</style>"
    "</head><body><h2>Home Mate ESP32 Gateway</h2>"
    "<form method='POST' action='/save'>"
    "<label>Wi-Fi SSID</label><input name='ssid' required>"
    "<label>Wi-Fi Password</label><input name='psk' type='password'>"
    "<label>Core IP (leave empty for UDP auto-discovery)</label><input name='host'>"
    "<label>Core Port (default 8932)</label><input name='core_port' type='number' min='1' max='65535' placeholder='8932'>"
    "<label>Core Token (optional)</label><input name='token' type='password'>"
    "<label>Wake Mode</label><select name='wake_mode'>"
    "<option value='keyword' selected>Keyword (recommended)</option>"
    "<option value='wake'>Legacy Wake</option></select>"
    "<label>Wake Keyword (optional, default 你好小智)</label><input name='wake_kw' placeholder='你好小智'>"
    "<button type='submit'>Save & Reboot</button></form></body></html>";
}  // namespace

WifiProvisioning::~WifiProvisioning() {
    if (initialized_.exchange(false, std::memory_order_acq_rel)) {
        if (wifi_event_instance_ != nullptr) {
            (void)esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                        wifi_event_instance_);
            wifi_event_instance_ = nullptr;
        }
        if (ip_event_instance_ != nullptr) {
            (void)esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                        ip_event_instance_);
            ip_event_instance_ = nullptr;
        }
    }
    // Prevent any in-flight ReconnectTimerCb error path from re-arming reconnect_timer_
    // while esp_timer_stop_blocking() / esp_timer_delete() tears it down.
    portal_active_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(timer_mutex_);
        if (reconnect_timer_ != nullptr) {
            (void)esp_timer_stop_blocking(reconnect_timer_, portMAX_DELAY);
            (void)esp_timer_delete(reconnect_timer_);
            reconnect_timer_ = nullptr;
        }
    }
    retry_count_.store(0, std::memory_order_release);
    reconnect_backoff_attempt_.store(0, std::memory_order_release);
    StopPortalHttpServer();
}

bool WifiProvisioning::LoadSettings(GatewaySettings* out) {
    if (out == nullptr) return false;
    *out = GatewaySettings{};
    out->core_port = CONFIG_HM_DEFAULT_CORE_PORT;
    out->wake_mode =
#ifdef CONFIG_HM_WAKE_EMIT_KEYWORD
        "keyword";
#else
        "wake";
#endif
    out->wake_keyword = CONFIG_HM_WAKE_KEYWORD;

    nvs_handle_t h = 0;
    if (nvs_open(kNvsNs, NVS_READONLY, &h) == ESP_OK) {
        out->wifi_ssid = ReadNvsString(h, "ssid");
        out->wifi_psk = ReadNvsString(h, "psk");
        out->core_host = ReadNvsString(h, "core_host");
        uint16_t port = 0;
        if (nvs_get_u16(h, "core_port", &port) == ESP_OK && port > 0) {
            out->core_port = port;
        }
        out->auth_token = ReadNvsString(h, "auth_token");
        std::string wm = ReadNvsString(h, "wake_mode");
        if (wm == "keyword" || wm == "wake") {
            out->wake_mode = wm;
        }
        std::string wk = ReadNvsString(h, "wake_kw");
        if (!wk.empty()) {
            out->wake_keyword = wk;
        }
        nvs_close(h);
    }

    // Fallback: reuse existing STA credentials stored in legacy NVS namespace "wifi"
    // so flashing over an already-provisioned board joins the LAN without SoftAP re-entry.
    if (out->wifi_ssid.empty()) {
        nvs_handle_t lh = 0;
        if (nvs_open("wifi", NVS_READONLY, &lh) == ESP_OK) {
            const std::string legacy_ssid = ReadNvsString(lh, "ssid");
            if (!legacy_ssid.empty()) {
                out->wifi_ssid = legacy_ssid;
                out->wifi_psk = ReadNvsString(lh, "password");
                ESP_LOGI(kTag, "Loaded fallback Wi-Fi SSID '%s' from legacy NVS",
                         out->wifi_ssid.c_str());
            }
            nvs_close(lh);
        }
    }
    return !out->wifi_ssid.empty();
}

bool WifiProvisioning::SaveSettings(const GatewaySettings& cfg) {
    nvs_handle_t h = 0;
    if (nvs_open(kNvsNs, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    nvs_set_str(h, "ssid", cfg.wifi_ssid.c_str());
    nvs_set_str(h, "psk", cfg.wifi_psk.c_str());
    nvs_set_str(h, "core_host", cfg.core_host.c_str());
    nvs_set_u16(h, "core_port", cfg.core_port);
    nvs_set_str(h, "auth_token", cfg.auth_token.c_str());
    if (!cfg.wake_mode.empty()) {
        nvs_set_str(h, "wake_mode", cfg.wake_mode.c_str());
    }
    if (!cfg.wake_keyword.empty()) {
        nvs_set_str(h, "wake_kw", cfg.wake_keyword.c_str());
    }
    const esp_err_t err = nvs_commit(h);
    nvs_close(h);
    return err == ESP_OK;
}

std::string WifiProvisioning::GetDeviceStableId() const {
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "esp32s3-%02x%02x%02x", mac[3], mac[4], mac[5]);
    return std::string(buf);
}

int WifiProvisioning::GetRssi() const {
    if (!connected_.load(std::memory_order_acquire)) {
        return 0;
    }
    wifi_ap_record_t ap = {};
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        return ap.rssi;
    }
    return 0;
}

std::string WifiProvisioning::GetConnectedSsid() const {
    std::lock_guard<std::mutex> lock(cfg_mutex_);
    return active_cfg_.wifi_ssid;
}

void WifiProvisioning::ReconnectTimerCb(void* arg) {
    auto* self = static_cast<WifiProvisioning*>(arg);
    if (self == nullptr) return;
    if (self->portal_active_.load(std::memory_order_acquire) ||
        self->connected_.load(std::memory_order_acquire)) {
        return;
    }
    const esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
        const bool ever = self->ever_connected_.load(std::memory_order_acquire);
        const uint32_t attempt =
            self->reconnect_backoff_attempt_.load(std::memory_order_acquire);
        const WifiDisconnectDecision retry = PlanWifiConnectErrorRetry(ever, attempt);
        self->reconnect_backoff_attempt_.store(retry.next_backoff_attempt,
                                               std::memory_order_release);
        ESP_LOGW(kTag, "Scheduled STA reconnect failed (%s); re-arming timer in %lu ms",
                 esp_err_to_name(err), static_cast<unsigned long>(retry.delay_ms));
        // Lock-free re-arm directly on the active one-shot handle so we never
        // invert locks against timer_mutex_ + esp_timer_stop_blocking().
        if (self->reconnect_timer_ != nullptr &&
            !self->portal_active_.load(std::memory_order_acquire) &&
            !self->connected_.load(std::memory_order_acquire)) {
            const uint64_t timeout_us = static_cast<uint64_t>(retry.delay_ms) * 1000ULL;
            (void)esp_timer_start_once(self->reconnect_timer_, timeout_us);
        }
    }
}

void WifiProvisioning::ScheduleReconnect(uint32_t delay_ms) {
    std::lock_guard<std::mutex> lock(timer_mutex_);
    if (reconnect_timer_ == nullptr || portal_active_.load(std::memory_order_acquire) ||
        connected_.load(std::memory_order_acquire)) {
        return;
    }
    (void)esp_timer_stop(reconnect_timer_);
    const uint64_t timeout_us = static_cast<uint64_t>(delay_ms) * 1000ULL;
    const esp_err_t err = esp_timer_start_once(reconnect_timer_, timeout_us);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "Failed to arm reconnect timer (%lu ms): %s",
                 static_cast<unsigned long>(delay_ms), esp_err_to_name(err));
    }
}

void WifiProvisioning::WifiEventHandler(void* arg, esp_event_base_t base, int32_t id,
                                        void* data) {
    auto* self = static_cast<WifiProvisioning*>(arg);
    if (self == nullptr) return;

    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        const esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK && !self->portal_active_.load(std::memory_order_acquire)) {
            const bool ever = self->ever_connected_.load(std::memory_order_acquire);
            const uint32_t attempt =
                self->reconnect_backoff_attempt_.load(std::memory_order_acquire);
            const WifiDisconnectDecision retry = PlanWifiConnectErrorRetry(ever, attempt);
            self->reconnect_backoff_attempt_.store(retry.next_backoff_attempt,
                                                   std::memory_order_release);
            ESP_LOGW(kTag, "Initial STA connect failed (%s); scheduling retry in %lu ms",
                     esp_err_to_name(err), static_cast<unsigned long>(retry.delay_ms));
            self->ScheduleReconnect(retry.delay_ms);
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        self->ap_client_count_.fetch_add(1U, std::memory_order_acq_rel);
        self->portal_last_activity_us_.store(esp_timer_get_time(), std::memory_order_release);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
        uint32_t cur = self->ap_client_count_.load(std::memory_order_acquire);
        while (cur > 0U &&
               !self->ap_client_count_.compare_exchange_weak(cur, cur - 1U,
                                                             std::memory_order_acq_rel)) {
        }
        self->portal_last_activity_us_.store(esp_timer_get_time(), std::memory_order_release);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const bool was = self->connected_.exchange(false, std::memory_order_acq_rel);
        if (was && self->on_link_changed_) {
            self->on_link_changed_(false);
        }
        if (!self->portal_active_.load(std::memory_order_acquire)) {
            const int n = self->retry_count_.fetch_add(1, std::memory_order_acq_rel) + 1;
            const bool ever = self->ever_connected_.load(std::memory_order_acquire);
            const uint32_t attempt =
                self->reconnect_backoff_attempt_.load(std::memory_order_acquire);
            const WifiDisconnectDecision decision =
                PlanWifiDisconnectReconnect(ever, was, n, attempt);
            if (decision.should_reconnect) {
                if (ever || was) {
                    self->reconnect_backoff_attempt_.store(decision.next_backoff_attempt,
                                                           std::memory_order_release);
                    ESP_LOGW(kTag, "Wi-Fi disconnected; scheduling reconnect in %lu ms (attempt %lu)",
                             static_cast<unsigned long>(decision.delay_ms),
                             static_cast<unsigned long>(attempt + 1U));
                } else {
                    ESP_LOGI(kTag, "Initial STA retry %d/%d in %lu ms", n, kMaxStaRetries,
                             static_cast<unsigned long>(decision.delay_ms));
                }
                self->ScheduleReconnect(decision.delay_ms);
            } else if (decision.request_portal) {
                ESP_LOGW(kTag, "STA failed after %d retries; scheduling SoftAP setup portal", n);
                // Defer esp_wifi_stop() / httpd_start() off the default event loop task.
                self->portal_requested_.store(true, std::memory_order_release);
            }
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        auto* ev = static_cast<ip_event_got_ip_t*>(data);
        self->retry_count_.store(0, std::memory_order_release);
        self->reconnect_backoff_attempt_.store(0, std::memory_order_release);
        self->ever_connected_.store(true, std::memory_order_release);
        self->connected_.store(true, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(self->timer_mutex_);
            if (self->reconnect_timer_ != nullptr) {
                (void)esp_timer_stop(self->reconnect_timer_);
            }
        }
        ESP_LOGI(kTag, "Wi-Fi STA connected, IP=" IPSTR, IP2STR(&ev->ip_info.ip));
        if (self->on_link_changed_) {
            self->on_link_changed_(true);
        }
    }
}

bool WifiProvisioning::StartStaOrPortal(const GatewaySettings& cfg,
                                        std::function<void(bool)> on_link_changed) {
    {
        std::lock_guard<std::mutex> lock(cfg_mutex_);
        active_cfg_ = cfg;
    }
    on_link_changed_ = std::move(on_link_changed);

    if (!initialized_.exchange(true, std::memory_order_acq_rel)) {
        ESP_ERROR_CHECK(esp_netif_init());
        esp_event_loop_create_default();
        esp_netif_create_default_wifi_sta();
        esp_netif_create_default_wifi_ap();

        {
            std::lock_guard<std::mutex> lock(timer_mutex_);
            if (reconnect_timer_ == nullptr) {
                esp_timer_create_args_t timer_args = {};
                timer_args.callback = &ReconnectTimerCb;
                timer_args.arg = this;
                timer_args.dispatch_method = ESP_TIMER_TASK;
                timer_args.name = "hm_wifi_reconn";
                timer_args.skip_unhandled_events = true;
                ESP_ERROR_CHECK(esp_timer_create(&timer_args, &reconnect_timer_));
            }
        }

        wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
        ESP_ERROR_CHECK(esp_wifi_init(&wcfg));
        ESP_ERROR_CHECK(esp_event_handler_instance_register(
            WIFI_EVENT, ESP_EVENT_ANY_ID, &WifiEventHandler, this, &wifi_event_instance_));
        ESP_ERROR_CHECK(esp_event_handler_instance_register(
            IP_EVENT, IP_EVENT_STA_GOT_IP, &WifiEventHandler, this, &ip_event_instance_));
    }

    GatewaySettings local_cfg;
    {
        std::lock_guard<std::mutex> lock(cfg_mutex_);
        local_cfg = active_cfg_;
    }

    // Second fallback: check ESP-IDF's own nvs.net80211 STA configuration.
    if (local_cfg.wifi_ssid.empty()) {
        if (esp_wifi_set_mode(WIFI_MODE_STA) == ESP_OK) {
            wifi_config_t saved = {};
            if (esp_wifi_get_config(WIFI_IF_STA, &saved) == ESP_OK && saved.sta.ssid[0] != '\0') {
                const size_t ssid_len =
                    strnlen(reinterpret_cast<const char*>(saved.sta.ssid), sizeof(saved.sta.ssid));
                const size_t psk_len = strnlen(reinterpret_cast<const char*>(saved.sta.password),
                                               sizeof(saved.sta.password));
                local_cfg.wifi_ssid.assign(reinterpret_cast<const char*>(saved.sta.ssid),
                                           ssid_len);
                local_cfg.wifi_psk.assign(reinterpret_cast<const char*>(saved.sta.password),
                                          psk_len);
                {
                    std::lock_guard<std::mutex> lock(cfg_mutex_);
                    active_cfg_.wifi_ssid = local_cfg.wifi_ssid;
                    active_cfg_.wifi_psk = local_cfg.wifi_psk;
                }
                ESP_LOGI(kTag, "Loaded fallback Wi-Fi SSID '%s' from ESP-IDF net80211 NVS",
                         local_cfg.wifi_ssid.c_str());
            }
        }
    }

    if (local_cfg.wifi_ssid.empty()) {
        EnterConfigPortal();
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(timer_mutex_);
        if (reconnect_timer_ != nullptr) {
            (void)esp_timer_stop_blocking(reconnect_timer_, portMAX_DELAY);
        }
        connected_.store(false, std::memory_order_release);
        retry_count_.store(0, std::memory_order_release);
        reconnect_backoff_attempt_.store(0, std::memory_order_release);
        portal_requested_.store(false, std::memory_order_release);
        portal_active_.store(false, std::memory_order_release);
    }
    StopPortalHttpServer();

    wifi_config_t sta_cfg = {};
    std::strncpy(reinterpret_cast<char*>(sta_cfg.sta.ssid), local_cfg.wifi_ssid.c_str(),
                 sizeof(sta_cfg.sta.ssid) - 1);
    std::strncpy(reinterpret_cast<char*>(sta_cfg.sta.password), local_cfg.wifi_psk.c_str(),
                 sizeof(sta_cfg.sta.password) - 1);
    sta_cfg.sta.threshold.authmode =
        local_cfg.wifi_psk.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA_PSK;
    sta_cfg.sta.pmf_cfg.capable = true;
    sta_cfg.sta.pmf_cfg.required = false;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(kTag, "Connecting Wi-Fi STA to '%s'...", local_cfg.wifi_ssid.c_str());
    return true;
}

void WifiProvisioning::PollPendingPortal() {
    if (portal_requested_.exchange(false, std::memory_order_acq_rel)) {
        EnterConfigPortal();
        return;
    }
    if (portal_active_.load(std::memory_order_acquire)) {
        GatewaySettings saved_cfg;
        {
            std::lock_guard<std::mutex> lock(cfg_mutex_);
            saved_cfg = active_cfg_;
        }
        const bool has_saved = !saved_cfg.wifi_ssid.empty();
        const uint32_t clients = ap_client_count_.load(std::memory_order_acquire);
        const int64_t now_us = esp_timer_get_time();
        const int64_t last_us = portal_last_activity_us_.load(std::memory_order_acquire);
        const uint64_t idle_ms =
            (now_us > last_us) ? static_cast<uint64_t>((now_us - last_us) / 1000LL) : 0ULL;
        if (ShouldExitIdlePortal(true, has_saved, clients, idle_ms)) {
            ESP_LOGW(kTag,
                     "SoftAP idle for %llu ms with 0 clients; closing open AP and retrying saved STA '%s'",
                     static_cast<unsigned long long>(idle_ms), saved_cfg.wifi_ssid.c_str());
            StopPortalHttpServer();
            esp_wifi_stop();
            portal_active_.store(false, std::memory_order_release);
            ap_client_count_.store(0U, std::memory_order_release);
            StartStaOrPortal(saved_cfg, on_link_changed_);
        }
    }
}

void WifiProvisioning::EnterConfigPortal() {
    if (portal_active_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    ap_client_count_.store(0U, std::memory_order_release);
    portal_last_activity_us_.store(esp_timer_get_time(), std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(timer_mutex_);
        if (reconnect_timer_ != nullptr) {
            (void)esp_timer_stop_blocking(reconnect_timer_, portMAX_DELAY);
        }
        retry_count_.store(0, std::memory_order_release);
        reconnect_backoff_attempt_.store(0, std::memory_order_release);
        portal_requested_.store(false, std::memory_order_release);
    }
    esp_wifi_stop();
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    char ap_ssid[32];
    std::snprintf(ap_ssid, sizeof(ap_ssid), "HomeMate-Setup-%02X%02X", mac[4], mac[5]);

    wifi_config_t ap_cfg = {};
    std::strncpy(reinterpret_cast<char*>(ap_cfg.ap.ssid), ap_ssid, sizeof(ap_cfg.ap.ssid) - 1);
    ap_cfg.ap.ssid_len = static_cast<uint8_t>(std::strlen(ap_ssid));
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.authmode = WIFI_AUTH_OPEN;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    StartPortalHttpServer();
    ESP_LOGI(kTag, "SoftAP setup portal started: SSID='%s' http://192.168.4.1/", ap_ssid);
}

void WifiProvisioning::StartPortalHttpServer() {
    if (httpd_ != nullptr) return;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 4096;
    if (httpd_start(&httpd_, &cfg) != ESP_OK) {
        ESP_LOGE(kTag, "Failed to start provisioning HTTP server");
        return;
    }
    httpd_uri_t get_root = {};
    get_root.uri = "/";
    get_root.method = HTTP_GET;
    get_root.handler = PortalGetHandler;
    get_root.user_ctx = this;
    httpd_register_uri_handler(httpd_, &get_root);

    httpd_uri_t post_save = {};
    post_save.uri = "/save";
    post_save.method = HTTP_POST;
    post_save.handler = PortalPostHandler;
    post_save.user_ctx = this;
    httpd_register_uri_handler(httpd_, &post_save);
}

void WifiProvisioning::StopPortalHttpServer() {
    if (httpd_ != nullptr) {
        httpd_stop(httpd_);
        httpd_ = nullptr;
    }
}

esp_err_t WifiProvisioning::PortalGetHandler(httpd_req_t* req) {
    if (auto* self = static_cast<WifiProvisioning*>(req->user_ctx); self != nullptr) {
        self->portal_last_activity_us_.store(esp_timer_get_time(), std::memory_order_release);
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, kPortalHtml, HTTPD_RESP_USE_STRLEN);
}

esp_err_t WifiProvisioning::PortalPostHandler(httpd_req_t* req) {
    auto* self = static_cast<WifiProvisioning*>(req->user_ctx);
    if (self != nullptr) {
        self->portal_last_activity_us_.store(esp_timer_get_time(), std::memory_order_release);
    }
    if (req->content_len > kMaxPortalBodyBytes) {
        httpd_resp_set_status(req, "413 Payload Too Large");
        httpd_resp_set_type(req, "text/plain; charset=utf-8");
        httpd_resp_sendstr(req, "Payload too large");
        return ESP_OK;
    }
    const size_t len = static_cast<size_t>(req->content_len);
    std::string body(len, '\0');
    int received = 0;
    int timeout_retries = 0;
    while (static_cast<size_t>(received) < len) {
        const int r = httpd_req_recv(req, body.data() + received, len - received);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeout_retries > 3) {
                httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "Request timeout");
                return ESP_FAIL;
            }
            continue;
        }
        if (r <= 0) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Incomplete body");
            return ESP_FAIL;
        }
        timeout_retries = 0;
        received += r;
    }
    body.resize(static_cast<size_t>(received));

    GatewaySettings next;
    {
        std::lock_guard<std::mutex> lock(self->cfg_mutex_);
        next = self->active_cfg_;
    }
    next.wifi_ssid = ParseFormField(body, "ssid");
    next.wifi_psk = ParseFormField(body, "psk");
    next.core_host = ParseFormField(body, "host");
    const std::string port_str = ParseFormField(body, "core_port");
    uint16_t parsed_port = 0;
    if (!port_str.empty()) {
        if (!ParsePortString(port_str, &parsed_port)) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid core_port (1..65535)");
            return ESP_OK;
        }
        next.core_port = parsed_port;
    }
    next.auth_token = ParseFormField(body, "token");
    const std::string wm = ParseFormField(body, "wake_mode");
    if (wm == "keyword" || wm == "wake") {
        next.wake_mode = wm;
    }
    const std::string wk = ParseFormField(body, "wake_kw");
    if (!wk.empty()) {
        next.wake_keyword = wk;
    }

    if (const char* err = ValidateProvisioningFields(next.wifi_ssid, next.wifi_psk, next.core_host,
                                                     next.auth_token, next.wake_keyword);
        err != nullptr) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, err);
        return ESP_OK;
    }
    self->SaveSettings(next);
    {
        std::lock_guard<std::mutex> lock(self->cfg_mutex_);
        self->active_cfg_ = next;
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr(req, "<h3>Saved! Rebooting...</h3>");
    vTaskDelay(pdMS_TO_TICKS(800));
    esp_restart();
    return ESP_OK;
}

}  // namespace hm
