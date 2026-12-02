// SPDX-License-Identifier: AGPL-3.0-only
// UDP :8933 LAN auto-discovery for hm-core (source-IP pinned, private-LAN validated,
// multi-Core candidate ranking).

#ifndef HM_PROTOCOL_DISCOVERY_H_
#define HM_PROTOCOL_DISCOVERY_H_

#include <cstdint>
#include <string>
#include <vector>

namespace hm {

struct DiscoveredCore {
    std::string host_ip;  // Always taken from UDP recvfrom() source address
    uint16_t gateway_port = 8932;
    uint16_t web_port = 8930;
    std::string core_id;
    std::string version;
    std::string room_name;
    bool voice_gateway_open = false;
    bool auth_required = false;
    bool lan_gateway_exempt = false;
};

// Pure host-testable ranking score for multi-Core LAN discovery:
//   3 = open voice gateway AND immediately connectable (token provided, or auth not required/exempt)
//   2 = open voice gateway (requires auth token not yet provisioned)
//   1 = closed voice gateway (fallback only)
inline int ScoreCoreCandidate(const DiscoveredCore& c, bool has_auth_token) {
    if (!c.voice_gateway_open) {
        return 1;
    }
    const bool auth_ok = has_auth_token || !c.auth_required || c.lan_gateway_exempt;
    return auth_ok ? 3 : 2;
}

// Pure host-testable selector: picks the highest-ranked candidate (first seen wins ties).
inline bool SelectBestCoreCandidate(const std::vector<DiscoveredCore>& candidates,
                                    bool has_auth_token,
                                    DiscoveredCore* out) {
    if (out == nullptr || candidates.empty()) {
        return false;
    }
    size_t best_idx = 0;
    int best_score = ScoreCoreCandidate(candidates[0], has_auth_token);
    for (size_t i = 1; i < candidates.size(); ++i) {
        const int s = ScoreCoreCandidate(candidates[i], has_auth_token);
        if (s > best_score) {
            best_score = s;
            best_idx = i;
        }
    }
    *out = candidates[best_idx];
    return true;
}

// Pure helper: returns true iff IPv4 address (network byte order) is RFC1918
// (10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16) or CGNAT/Tailscale (100.64.0.0/10).
bool IsPrivateLanIpv4(uint32_t ip_be);

// Broadcasts {"type":"home_mate_discover"} on UDP `udp_port` (default 8933),
// collects valid `home_mate_beacon` replies across a short multi-Core window,
// and picks the best connectable LAN Core.
bool DiscoverCoreOnLan(uint16_t udp_port, uint32_t timeout_ms, bool has_auth_token,
                       DiscoveredCore* out);

}  // namespace hm

#endif  // HM_PROTOCOL_DISCOVERY_H_
