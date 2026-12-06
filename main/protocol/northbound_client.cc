// SPDX-License-Identifier: AGPL-3.0-only
// Northbound v2 TCP :8932 NDJSON client.

#include "protocol/northbound_client.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <fcntl.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <sys/select.h>

namespace hm {

namespace {
constexpr const char* kTag = "HM_NB";

char* AllocPsramBuf(size_t size) {
    void* p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p == nullptr) {
        p = heap_caps_malloc(size, MALLOC_CAP_8BIT);
    }
    return static_cast<char*>(p);
}

int64_t NowMs() {
    return esp_timer_get_time() / 1000;
}
}  // namespace

NorthboundClient::NorthboundClient() {
    rx_buf_ = AllocPsramBuf(kRxSteadyCap);
    rx_cap_ = rx_buf_ != nullptr ? kRxSteadyCap : 0;
    rx_len_ = 0;
    tx_sem_ = xSemaphoreCreateBinary();
    tx_task_running_.store(true, std::memory_order_release);
    tx_task_exited_.store(false, std::memory_order_release);
    if (xTaskCreatePinnedToCore(TxTaskEntry, "hm_nb_tx", 4096, this, 4, &tx_task_, 0) != pdPASS) {
        tx_task_ = nullptr;
        tx_task_running_.store(false, std::memory_order_release);
        tx_task_exited_.store(true, std::memory_order_release);
        ESP_LOGE(kTag, "Failed to create hm_nb_tx task");
    }
}

NorthboundClient::~NorthboundClient() {
    Disconnect();
    tx_task_running_.store(false, std::memory_order_release);
    if (tx_sem_ != nullptr) {
        xSemaphoreGive(tx_sem_);
    }
    // Wait until hm_nb_tx has cleanly exited before destroying tx_sem_/mutexes.
    for (int waited_ms = 0; !tx_task_exited_.load(std::memory_order_acquire) && waited_ms < 6000;
         waited_ms += 10) {
        if (tx_sem_ != nullptr) {
            xSemaphoreGive(tx_sem_);
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ClearTxQueues();
    if (tx_sem_ != nullptr) {
        vSemaphoreDelete(tx_sem_);
        tx_sem_ = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(tx_mutex_);
        if (sock_ >= 0) {
            lwip_close(sock_);
            sock_ = -1;
        }
    }
    if (rx_buf_ != nullptr) {
        heap_caps_free(rx_buf_);
        rx_buf_ = nullptr;
        rx_cap_ = 0;
    }
}

void NorthboundClient::TxTaskEntry(void* arg) {
    auto* self = static_cast<NorthboundClient*>(arg);
    self->RunTxLoop();
    self->tx_task_exited_.store(true, std::memory_order_release);
    vTaskDelete(nullptr);
}

void NorthboundClient::ClearTxQueues() {
    std::lock_guard<std::mutex> lock(tx_queue_mutex_);
    control_tx_queue_.clear();
    audio_tx_queue_.clear();
}

void NorthboundClient::RunTxLoop() {
    while (tx_task_running_.load(std::memory_order_acquire)) {
        TxItem item;
        bool has_frame = false;
        {
            std::lock_guard<std::mutex> lock(tx_queue_mutex_);
            if (!control_tx_queue_.empty()) {
                item = std::move(control_tx_queue_.front());
                control_tx_queue_.pop_front();
                has_frame = true;
            } else if (!audio_tx_queue_.empty()) {
                item = std::move(audio_tx_queue_.front());
                audio_tx_queue_.pop_front();
                has_frame = true;
            }
        }
        if (!has_frame) {
            if (tx_sem_ != nullptr) {
                xSemaphoreTake(tx_sem_, pdMS_TO_TICKS(100));
            } else {
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            continue;
        }
        if (!connected_.load(std::memory_order_acquire) ||
            item.epoch != conn_epoch_.load(std::memory_order_acquire)) {
            // Drop frames belonging to an already-closed connection epoch.
            continue;
        }
        if (!SendLineForEpoch(item.frame, item.epoch)) {
            ESP_LOGW(kTag, "Async TX send failed (epoch=%llu); closing stalled link",
                     static_cast<unsigned long long>(item.epoch));
            DisconnectIfEpoch(item.epoch);
        }
    }
}

void NorthboundClient::Configure(const HelloDeviceDescriptor& descriptor,
                                 std::optional<uint32_t> aec_tail_ms,
                                 const std::string& auth_token,
                                 Callbacks callbacks,
                                 const std::string& profile_version) {
    descriptor_ = descriptor;
    aec_tail_ms_ = aec_tail_ms;
    auth_token_ = auth_token;
    profile_version_ = profile_version;
    callbacks_ = std::move(callbacks);
}

bool NorthboundClient::EnsureRxCapacity(size_t needed) {
    if (needed <= rx_cap_) {
        return true;
    }
    if (needed > kRxMaxCap) {
        ESP_LOGE(kTag, "RX line exceeded hard cap (%u > %u)",
                 static_cast<unsigned>(needed), static_cast<unsigned>(kRxMaxCap));
        return false;
    }
    size_t new_cap = rx_cap_ > 0 ? rx_cap_ : kRxSteadyCap;
    while (new_cap < needed) {
        new_cap = std::min(kRxMaxCap, new_cap * 2);
    }
    char* next = AllocPsramBuf(new_cap);
    if (next == nullptr) {
        ESP_LOGE(kTag, "Failed to grow PSRAM RX buffer to %u bytes", static_cast<unsigned>(new_cap));
        return false;
    }
    if (rx_buf_ != nullptr && rx_len_ > 0) {
        std::memcpy(next, rx_buf_, rx_len_);
    }
    if (rx_buf_ != nullptr) {
        heap_caps_free(rx_buf_);
    }
    rx_buf_ = next;
    rx_cap_ = new_cap;
    ESP_LOGI(kTag, "Expanded PSRAM RX line buffer to %u bytes", static_cast<unsigned>(rx_cap_));
    return true;
}

void NorthboundClient::ShrinkRxToSteady() {
    if (rx_cap_ <= kRxSteadyCap || rx_len_ > kRxSteadyCap) {
        return;
    }
    char* steady = AllocPsramBuf(kRxSteadyCap);
    if (steady == nullptr) {
        return;
    }
    if (rx_len_ > 0 && rx_buf_ != nullptr) {
        std::memcpy(steady, rx_buf_, rx_len_);
    }
    if (rx_buf_ != nullptr) {
        heap_caps_free(rx_buf_);
    }
    rx_buf_ = steady;
    rx_cap_ = kRxSteadyCap;
    ESP_LOGI(kTag, "Shrunk PSRAM RX line buffer back to %u bytes", static_cast<unsigned>(rx_cap_));
}

bool NorthboundClient::SendRawLocked(const char* data, size_t len) {
    if (sock_ < 0 || data == nullptr || len == 0) {
        return false;
    }
    size_t sent = 0;
    while (sent < len) {
        const ssize_t n = lwip_send(sock_, data + sent, len - sent, 0);
        if (n <= 0) {
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool NorthboundClient::SendLine(const std::string& json_frame) {
    // Coalesce payload + trailing '\n' into a single lwip_send so TCP_NODELAY
    // never emits a separate 1-byte newline segment per frame.
    std::string wire;
    wire.reserve(json_frame.size() + 1);
    wire.append(json_frame);
    wire.push_back('\n');

    std::lock_guard<std::mutex> lock(tx_mutex_);
    if (sock_ < 0) {
        return false;
    }
    return SendRawLocked(wire.data(), wire.size());
}

bool NorthboundClient::SendLineForEpoch(const std::string& json_frame, uint64_t expected_epoch) {
    std::string wire;
    wire.reserve(json_frame.size() + 1);
    wire.append(json_frame);
    wire.push_back('\n');

    std::lock_guard<std::mutex> lock(tx_mutex_);
    // If a reconnect or disconnect already advanced conn_epoch_, silently drop
    // this stale frame instead of writing to a newer socket or killing it.
    if (conn_epoch_.load(std::memory_order_acquire) != expected_epoch ||
        !connected_.load(std::memory_order_acquire) || sock_ < 0) {
        return true;
    }
    return SendRawLocked(wire.data(), wire.size());
}

bool NorthboundClient::EnqueueAudioLine(std::string json_frame) {
    if (!connected_.load(std::memory_order_acquire) || json_frame.empty()) {
        return false;
    }
    const uint64_t epoch = conn_epoch_.load(std::memory_order_acquire);
    if (epoch == 0 || !connected_.load(std::memory_order_acquire)) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(tx_queue_mutex_);
        if (audio_tx_queue_.size() >= kMaxAudioTxQueue) {
            audio_tx_queue_.pop_front();
        }
        audio_tx_queue_.push_back(TxItem{epoch, std::move(json_frame)});
    }
    if (tx_sem_ != nullptr) {
        xSemaphoreGive(tx_sem_);
    }
    return true;
}

bool NorthboundClient::EnqueueControlLine(std::string json_frame) {
    if (!connected_.load(std::memory_order_acquire) || json_frame.empty()) {
        return false;
    }
    const uint64_t epoch = conn_epoch_.load(std::memory_order_acquire);
    if (epoch == 0 || !connected_.load(std::memory_order_acquire)) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(tx_queue_mutex_);
        if (control_tx_queue_.size() >= kMaxControlTxQueue) {
            control_tx_queue_.pop_front();
        }
        control_tx_queue_.push_back(TxItem{epoch, std::move(json_frame)});
    }
    if (tx_sem_ != nullptr) {
        xSemaphoreGive(tx_sem_);
    }
    return true;
}

void NorthboundClient::Disconnect() {
    // Signal ConnectAndRun() to exit and wake any blocked select()/recv() via shutdown().
    // ConnectAndRun() remains the sole owner of lwip_close(sock_) and connected_/on_disconnected
    // teardown so foreign threads (e.g., Wi-Fi event task) never race lwip_close() or suppress
    // AudioPipeline::ResetOnDisconnect().
    stop_requested_.store(true, std::memory_order_release);
    ClearTxQueues();
    std::lock_guard<std::mutex> lock(tx_mutex_);
    if (sock_ >= 0) {
        lwip_shutdown(sock_, SHUT_RDWR);
    }
}

void NorthboundClient::DisconnectIfEpoch(uint64_t expected_epoch) {
    bool matched = false;
    {
        std::lock_guard<std::mutex> lock(tx_mutex_);
        if (conn_epoch_.load(std::memory_order_acquire) == expected_epoch) {
            matched = true;
            stop_requested_.store(true, std::memory_order_release);
            if (sock_ >= 0) {
                lwip_shutdown(sock_, SHUT_RDWR);
            }
        }
    }
    if (matched) {
        ClearTxQueues();
    }
}

bool NorthboundClient::ConnectAndRun(const std::string& host, uint16_t port) {
    if (rx_buf_ == nullptr) {
        rx_buf_ = AllocPsramBuf(kRxSteadyCap);
        rx_cap_ = rx_buf_ != nullptr ? kRxSteadyCap : 0;
        if (rx_buf_ == nullptr) {
            return false;
        }
    }
    rx_len_ = 0;
    stop_requested_.store(false, std::memory_order_release);

    struct sockaddr_in dest = {};
    dest.sin_family = AF_INET;
    dest.sin_port = htons(port);
    if (inet_pton(AF_INET, host.c_str(), &dest.sin_addr) != 1) {
        struct addrinfo hints = {};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        struct addrinfo* res = nullptr;
        if (lwip_getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || res == nullptr) {
            ESP_LOGW(kTag, "DNS lookup failed for %s", host.c_str());
            return false;
        }
        dest.sin_addr = reinterpret_cast<struct sockaddr_in*>(res->ai_addr)->sin_addr;
        lwip_freeaddrinfo(res);
    }

    const int fd = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        ESP_LOGE(kTag, "TCP socket creation failed");
        return false;
    }

    int flag = 1;
    lwip_setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &flag, sizeof(flag));
    lwip_setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &flag, sizeof(flag));
    int keepidle = 30;
    int keepintvl = 10;
    int keepcnt = 3;
    lwip_setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &keepidle, sizeof(keepidle));
    lwip_setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &keepintvl, sizeof(keepintvl));
    lwip_setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &keepcnt, sizeof(keepcnt));

    struct timeval tx_to = {};
    tx_to.tv_sec = 5;
    lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tx_to, sizeof(tx_to));

    ESP_LOGI(kTag, "Connecting to hm-core %s:%u ...", host.c_str(), port);
    // Bounded 5 s non-blocking connect so unreachable LAN IPs never stall 75 s.
    const int orig_flags = lwip_fcntl(fd, F_GETFL, 0);
    lwip_fcntl(fd, F_SETFL, orig_flags | O_NONBLOCK);
    int rc = lwip_connect(fd, reinterpret_cast<struct sockaddr*>(&dest), sizeof(dest));
    if (rc != 0) {
        if (errno != EINPROGRESS) {
            ESP_LOGW(kTag, "TCP connect to %s:%u failed (errno=%d)", host.c_str(), port, errno);
            lwip_close(fd);
            return false;
        }
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(fd, &wfds);
        struct timeval ctv = {};
        ctv.tv_sec = 5;
        const int sel = lwip_select(fd + 1, nullptr, &wfds, nullptr, &ctv);
        int so_err = 0;
        socklen_t so_len = sizeof(so_err);
        if (sel <= 0 || lwip_getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &so_len) != 0 ||
            so_err != 0) {
            ESP_LOGW(kTag, "TCP connect to %s:%u timed out/failed (sel=%d err=%d)",
                     host.c_str(), port, sel, so_err);
            lwip_close(fd);
            return false;
        }
    }
    lwip_fcntl(fd, F_SETFL, orig_flags);

    {
        std::lock_guard<std::mutex> lock(tx_mutex_);
        sock_ = fd;
        conn_epoch_.fetch_add(1, std::memory_order_acq_rel);
    }

    // Send Northbound v2 Hello immediately and timestamp for RTT estimation.
    const std::string hello =
        EncodeHelloFrame(descriptor_, aec_tail_ms_, auth_token_, profile_version_);
    const int64_t hello_sent_ms = NowMs();
    handshake_rtt_ms_.store(0, std::memory_order_release);
    if (!SendLine(hello)) {
        ESP_LOGW(kTag, "Failed to send Hello frame");
        std::lock_guard<std::mutex> lock(tx_mutex_);
        if (sock_ >= 0) {
            lwip_close(sock_);
            sock_ = -1;
        }
        return false;
    }

    bool handshake_done = false;
    std::string close_reason = "eof";
    int64_t last_rx_ms = NowMs();
    int64_t last_keepalive_ms = last_rx_ms;

    while (!stop_requested_.load(std::memory_order_acquire)) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        struct timeval tv = {};
        tv.tv_sec = 1;
        tv.tv_usec = 0;

        const int ready = lwip_select(fd + 1, &rfds, nullptr, nullptr, &tv);
        const int64_t now = NowMs();

        if (stop_requested_.load(std::memory_order_acquire)) {
            close_reason = "local_disconnect";
            break;
        }

        if (ready < 0) {
            close_reason = "select_error";
            break;
        }

        if (ready == 0) {
            if (!handshake_done && (now - last_rx_ms) > 5000) {
                close_reason = "hello_timeout";
                break;
            }
            if (handshake_done && (now - last_keepalive_ms) >= kKeepaliveIdleMs) {
                last_keepalive_ms = now;
                if (callbacks_.build_keepalive_frame) {
                    const std::string ka = callbacks_.build_keepalive_frame();
                    if (!ka.empty() && !SendLine(ka)) {
                        close_reason = "keepalive_send_failed";
                        break;
                    }
                }
            }
            continue;
        }

        // Ensure room for incoming chunk (up to 4 KiB read slice).
        if (rx_len_ + 4096 > rx_cap_) {
            if (!EnsureRxCapacity(rx_len_ + 4096)) {
                close_reason = "rx_line_overflow";
                break;
            }
        }

        const ssize_t n = lwip_recv(fd, rx_buf_ + rx_len_, rx_cap_ - rx_len_, 0);
        if (n <= 0) {
            close_reason = stop_requested_.load(std::memory_order_acquire)
                               ? "local_disconnect"
                               : ((n == 0) ? "peer_closed" : "recv_error");
            break;
        }
        rx_len_ += static_cast<size_t>(n);
        last_rx_ms = now;

        // Extract complete '\n'-delimited NDJSON lines.
        size_t start = 0;
        while (start < rx_len_) {
            void* nl_ptr = std::memchr(rx_buf_ + start, '\n', rx_len_ - start);
            if (nl_ptr == nullptr) {
                break;
            }
            const size_t nl_pos = static_cast<size_t>(static_cast<char*>(nl_ptr) - rx_buf_);
            size_t line_len = nl_pos - start;
            if (line_len > 0 && rx_buf_[start + line_len - 1] == '\r') {
                --line_len;
            }
            if (line_len > 0) {
                CoreFrame frame;
                if (ParseCoreFrame(rx_buf_ + start, line_len, &frame)) {
                    if (!handshake_done) {
                        if (frame.type == CoreFrameType::kHelloAck) {
                            const uint64_t rtt_ms =
                                (now > hello_sent_ms)
                                    ? static_cast<uint64_t>(now - hello_sent_ms)
                                    : 0ULL;
                            handshake_rtt_ms_.store(rtt_ms, std::memory_order_release);
                            handshake_done = true;
                            connected_.store(true, std::memory_order_release);
                            last_keepalive_ms = now;
                            ESP_LOGI(kTag, "HelloAck: core=%s proto=%u gen=%llu",
                                     frame.core_version.c_str(),
                                     static_cast<unsigned>(frame.protocol),
                                     static_cast<unsigned long long>(frame.generation));
                            if (callbacks_.on_connected) {
                                callbacks_.on_connected(frame.generation);
                            }
                        } else if (frame.type == CoreFrameType::kHelloReject) {
                            ESP_LOGE(kTag, "HelloReject: %s", frame.reason.c_str());
                            close_reason = "hello_reject:" + frame.reason;
                            if (callbacks_.on_rejected) {
                                callbacks_.on_rejected(frame.reason);
                            }
                            stop_requested_.store(true, std::memory_order_release);
                            break;
                        }
                    } else if (callbacks_.on_frame) {
                        callbacks_.on_frame(frame);
                    }
                } else {
                    ESP_LOGW(kTag, "Ignoring malformed JSON line (%u bytes)",
                             static_cast<unsigned>(line_len));
                }
            }
            start = nl_pos + 1;
        }

        if (start > 0) {
            const size_t rem = rx_len_ - start;
            if (rem > 0) {
                std::memmove(rx_buf_, rx_buf_ + start, rem);
            }
            rx_len_ = rem;
            // Reclaim PSRAM immediately after a large DisplayImage frame finishes.
            if (rx_cap_ > kRxSteadyCap && rx_len_ < kRxSteadyCap / 2) {
                ShrinkRxToSteady();
            }
        }
    }

    const bool was_connected = connected_.exchange(false, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lock(tx_mutex_);
        conn_epoch_.fetch_add(1, std::memory_order_acq_rel);
        if (sock_ >= 0) {
            lwip_close(sock_);
            sock_ = -1;
        }
    }
    ClearTxQueues();
    rx_len_ = 0;
    ShrinkRxToSteady();

    if ((was_connected || handshake_done) && callbacks_.on_disconnected) {
        callbacks_.on_disconnected(close_reason);
    }
    ESP_LOGW(kTag, "Northbound link closed (%s)", close_reason.c_str());
    return handshake_done;
}

}  // namespace hm
