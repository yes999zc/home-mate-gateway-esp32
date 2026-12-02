// SPDX-License-Identifier: AGPL-3.0-only
// Northbound v2 TCP :8932 NDJSON client with PSRAM dynamic line buffer
// (32 KiB steady-state -> expands up to 768 KiB for DisplayImage -> shrinks back).

#ifndef HM_PROTOCOL_NORTHBOUND_CLIENT_H_
#define HM_PROTOCOL_NORTHBOUND_CLIENT_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

#include "protocol/northbound_frames.h"

namespace hm {

class NorthboundClient {
public:
    static constexpr size_t kRxSteadyCap = 32 * 1024;
    static constexpr size_t kRxMaxCap = 768 * 1024;
    static constexpr uint32_t kKeepaliveIdleMs = 45000;

    struct Callbacks {
        std::function<void(uint64_t generation)> on_connected;
        std::function<void(const std::string& reason)> on_disconnected;
        std::function<void(const std::string& reason)> on_rejected;
        std::function<void(const CoreFrame& frame)> on_frame;
        std::function<std::string()> build_keepalive_frame;
    };

    NorthboundClient();
    ~NorthboundClient();

    void Configure(const HelloDeviceDescriptor& descriptor,
                   std::optional<uint32_t> aec_tail_ms,
                   const std::string& auth_token,
                   Callbacks callbacks);

    // Connect to host:port and run the blocking RX loop until disconnect or Stop().
    // Returns false if TCP connect or Hello handshake failed.
    bool ConnectAndRun(const std::string& host, uint16_t port);

    void Disconnect();

    // Thread-safe NDJSON line send (appends '\n'). Returns false if disconnected or write fails.
    bool SendLine(const std::string& json_frame);

    bool IsConnected() const { return connected_.load(std::memory_order_acquire); }
    uint64_t NextSeq() { return seq_.fetch_add(1, std::memory_order_relaxed); }

private:
    bool EnsureRxCapacity(size_t needed);
    void ShrinkRxToSteady();
    bool SendRawLocked(const char* data, size_t len);

    HelloDeviceDescriptor descriptor_;
    std::optional<uint32_t> aec_tail_ms_;
    std::string auth_token_;
    Callbacks callbacks_;

    std::mutex tx_mutex_;
    int sock_ = -1;
    std::atomic<bool> connected_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<uint64_t> seq_{1};

    char* rx_buf_ = nullptr;
    size_t rx_cap_ = 0;
    size_t rx_len_ = 0;
};

}  // namespace hm

#endif  // HM_PROTOCOL_NORTHBOUND_CLIENT_H_
