// SPDX-License-Identifier: AGPL-3.0-only
// UDP :8933 LAN auto-discovery for hm-core with multi-Core candidate ranking.

#include "protocol/discovery.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cJSON.h>
#include <cstring>
#include <esp_log.h>
#include <esp_timer.h>
#include <lwip/sockets.h>
#include <sys/time.h>

namespace hm {

namespace {
constexpr const char* kTag = "HM_DISC";
constexpr const char* kDiscoverProbe = "{\"type\":\"home_mate_discover\"}";
constexpr int64_t kPostFirstBeaconWindowMs = 350;
}  // namespace

bool IsPrivateLanIpv4(uint32_t ip_be) {
    const uint32_t ip = ntohl(ip_be);
    const uint8_t a = static_cast<uint8_t>((ip >> 24) & 0xFF);
    const uint8_t b = static_cast<uint8_t>((ip >> 16) & 0xFF);
    // 10.0.0.0/8
    if (a == 10) return true;
    // 172.16.0.0/12
    if (a == 172 && (b >= 16 && b <= 31)) return true;
    // 192.168.0.0/16
    if (a == 192 && b == 168) return true;
    // 100.64.0.0/10 (Carrier-Grade NAT / private overlay)
    if (a == 100 && (b >= 64 && b <= 127)) return true;
    return false;
}

bool DiscoverCoresOnLan(uint16_t udp_port, uint32_t timeout_ms, bool has_auth_token,
                        std::vector<DiscoveredCore>* out) {
    if (out == nullptr) {
        return false;
    }
    out->clear();

    const int sock = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGW(kTag, "UDP socket creation failed");
        return false;
    }

    int broadcast = 1;
    lwip_setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &broadcast, sizeof(broadcast));

    struct sockaddr_in bcast_addr = {};
    bcast_addr.sin_family = AF_INET;
    bcast_addr.sin_port = htons(udp_port);
    bcast_addr.sin_addr.s_addr = htonl(INADDR_BROADCAST);

    // Send 2 quick probes for UDP reliability over Wi-Fi.
    for (int i = 0; i < 2; ++i) {
        lwip_sendto(sock, kDiscoverProbe, std::strlen(kDiscoverProbe), 0,
                    reinterpret_cast<struct sockaddr*>(&bcast_addr), sizeof(bcast_addr));
    }

    char buf[1536];
    std::vector<DiscoveredCore> candidates;
    const int64_t start_ms = esp_timer_get_time() / 1000;
    int64_t deadline_ms = start_ms + static_cast<int64_t>(timeout_ms);

    for (int tries = 0; tries < 128; ++tries) {
        const int64_t now_ms = esp_timer_get_time() / 1000;
        const int64_t remain_ms = deadline_ms - now_ms;
        if (remain_ms <= 0) {
            break;
        }
        struct timeval tv = {};
        tv.tv_sec = static_cast<time_t>(remain_ms / 1000);
        tv.tv_usec = static_cast<suseconds_t>((remain_ms % 1000) * 1000);
        lwip_setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        struct sockaddr_in src = {};
        socklen_t src_len = sizeof(src);
        const ssize_t n = lwip_recvfrom(sock, buf, sizeof(buf) - 1, 0,
                                        reinterpret_cast<struct sockaddr*>(&src), &src_len);
        if (n <= 0) {
            break;
        }
        buf[n] = '\0';

        // Security guard: accept only private-LAN sources and pin Core IP from packet header.
        if (!IsPrivateLanIpv4(src.sin_addr.s_addr)) {
            ESP_LOGW(kTag, "Ignoring discovery packet from non-private source IP");
            continue;
        }

        cJSON* root = cJSON_ParseWithLength(buf, static_cast<size_t>(n));
        if (root == nullptr) {
            continue;
        }
        const cJSON* type_item = cJSON_GetObjectItemCaseSensitive(root, "type");
        if (!cJSON_IsString(type_item) ||
            std::strcmp(type_item->valuestring, "home_mate_beacon") != 0) {
            cJSON_Delete(root);
            continue;
        }

        DiscoveredCore cand;
        char ip_str[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &src.sin_addr, ip_str, sizeof(ip_str));
        cand.host_ip = ip_str;

        const cJSON* gw_port = cJSON_GetObjectItemCaseSensitive(root, "gateway_port");
        cand.gateway_port = (cJSON_IsNumber(gw_port) && gw_port->valueint > 0 &&
                             gw_port->valueint <= 65535)
                                ? static_cast<uint16_t>(gw_port->valueint)
                                : 8932;

        const cJSON* web_port = cJSON_GetObjectItemCaseSensitive(root, "web_port");
        cand.web_port = (cJSON_IsNumber(web_port) && web_port->valueint > 0 &&
                         web_port->valueint <= 65535)
                            ? static_cast<uint16_t>(web_port->valueint)
                            : 8930;

        const cJSON* core_id = cJSON_GetObjectItemCaseSensitive(root, "core_id");
        if (cJSON_IsString(core_id) && core_id->valuestring != nullptr) {
            cand.core_id = core_id->valuestring;
        }
        const cJSON* version = cJSON_GetObjectItemCaseSensitive(root, "version");
        if (cJSON_IsString(version) && version->valuestring != nullptr) {
            cand.version = version->valuestring;
        }
        const cJSON* room = cJSON_GetObjectItemCaseSensitive(root, "room_name");
        if (cJSON_IsString(room) && room->valuestring != nullptr) {
            cand.room_name = room->valuestring;
        }
        const cJSON* open = cJSON_GetObjectItemCaseSensitive(root, "voice_gateway_open");
        cand.voice_gateway_open = cJSON_IsBool(open) && cJSON_IsTrue(open);
        const cJSON* auth = cJSON_GetObjectItemCaseSensitive(root, "auth_required");
        cand.auth_required = cJSON_IsBool(auth) && cJSON_IsTrue(auth);
        const cJSON* exempt = cJSON_GetObjectItemCaseSensitive(root, "lan_gateway_exempt");
        cand.lan_gateway_exempt = cJSON_IsBool(exempt) && cJSON_IsTrue(exempt);
        cJSON_Delete(root);

        const bool duplicate = std::any_of(candidates.begin(), candidates.end(),
                                           [&](const DiscoveredCore& e) {
                                               return e.host_ip == cand.host_ip &&
                                                      e.gateway_port == cand.gateway_port;
                                           });
        if (!duplicate) {
            ESP_LOGI(kTag,
                     "Beacon %s:%u room='%s' id=%s ver=%s open=%d auth=%d exempt=%d",
                     cand.host_ip.c_str(), cand.gateway_port, cand.room_name.c_str(),
                     cand.core_id.c_str(), cand.version.c_str(),
                     cand.voice_gateway_open ? 1 : 0, cand.auth_required ? 1 : 0,
                     cand.lan_gateway_exempt ? 1 : 0);
            const bool is_first = candidates.empty();
            candidates.push_back(cand);
            // Collect replies from other LAN Cores for a short 350 ms window after the first
            // beacon so multi-room households log and rank all reachable Cores cleanly.
            if (is_first) {
                const int64_t after_first = (esp_timer_get_time() / 1000) + kPostFirstBeaconWindowMs;
                if (after_first < deadline_ms) {
                    deadline_ms = after_first;
                }
            }
        }
    }

    lwip_close(sock);

    if (candidates.empty()) {
        return false;
    }
    *out = RankCoreCandidates(std::move(candidates), has_auth_token);
    const DiscoveredCore& top = out->front();
    ESP_LOGI(kTag,
             "Ranked %u LAN Core(s); primary %s:%u room='%s' id=%s ver=%s open=%d auth=%d exempt=%d",
             static_cast<unsigned>(out->size()), top.host_ip.c_str(), top.gateway_port,
             top.room_name.c_str(), top.core_id.c_str(), top.version.c_str(),
             top.voice_gateway_open ? 1 : 0, top.auth_required ? 1 : 0,
             top.lan_gateway_exempt ? 1 : 0);
    return true;
}

bool DiscoverCoreOnLan(uint16_t udp_port, uint32_t timeout_ms, bool has_auth_token,
                       DiscoveredCore* out) {
    if (out == nullptr) {
        return false;
    }
    *out = DiscoveredCore{};
    std::vector<DiscoveredCore> ranked;
    if (!DiscoverCoresOnLan(udp_port, timeout_ms, has_auth_token, &ranked) || ranked.empty()) {
        return false;
    }
    *out = ranked.front();
    return true;
}

}  // namespace hm
