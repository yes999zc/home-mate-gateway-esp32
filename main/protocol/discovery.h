// SPDX-License-Identifier: AGPL-3.0-only
// UDP :8933 LAN auto-discovery for hm-core (source-IP pinned, private-LAN validated,
// multi-Core candidate ranking).

#ifndef HM_PROTOCOL_DISCOVERY_H_
#define HM_PROTOCOL_DISCOVERY_H_

#include <algorithm>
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

// Pure host-testable stable ranking: orders candidates from highest to lowest score
// while preserving first-seen order within ties so failover tries every reachable Core.
inline std::vector<DiscoveredCore> RankCoreCandidates(std::vector<DiscoveredCore> candidates,
                                                      bool has_auth_token) {
    std::stable_sort(candidates.begin(), candidates.end(),
                     [has_auth_token](const DiscoveredCore& a, const DiscoveredCore& b) {
                         return ScoreCoreCandidate(a, has_auth_token) >
                                ScoreCoreCandidate(b, has_auth_token);
                     });
    return candidates;
}

// Pure host-testable stable ranking with session unauthorized-host demotion:
// Any Core host that already rejected our provisioned auth_token with "unauthorized"
// during the current session is demoted to score 0 so reconnects immediately prefer
// lan_gateway_exempt or non-auth Cores instead of repeatedly colliding on a stale NVS token.
inline std::vector<DiscoveredCore> RankCoreCandidatesWithExclusions(
    std::vector<DiscoveredCore> candidates, bool has_auth_token,
    const std::vector<std::string>& unauthorized_hosts) {
    auto effective_score = [has_auth_token, &unauthorized_hosts](const DiscoveredCore& c) -> int {
        const bool rejected =
            std::find(unauthorized_hosts.begin(), unauthorized_hosts.end(), c.host_ip) !=
            unauthorized_hosts.end();
        if (rejected) {
            return 0;
        }
        return ScoreCoreCandidate(c, has_auth_token);
    };
    std::stable_sort(candidates.begin(), candidates.end(),
                     [&effective_score](const DiscoveredCore& a, const DiscoveredCore& b) {
                         return effective_score(a) > effective_score(b);
                     });
    return candidates;
}

// Pure host-testable policy for stale NVS auth_token fallback against hm-core:
// hm-core only applies `lan_gateway_exempt` when `Hello.auth_token` is omitted (`None`).
// If a Core advertises `lan_gateway_exempt` (or `!auth_required`) and rejects a stale
// provisioned token with "unauthorized", retry once with an empty token before failing over.
inline bool ShouldRetryWithoutAuthToken(const DiscoveredCore& target, bool has_auth_token,
                                        bool rejected_unauthorized) {
    return rejected_unauthorized && has_auth_token &&
           (target.lan_gateway_exempt || !target.auth_required);
}

// Pure host-testable selector: picks the highest-ranked candidate (first seen wins ties).
inline bool SelectBestCoreCandidate(const std::vector<DiscoveredCore>& candidates,
                                    bool has_auth_token,
                                    DiscoveredCore* out) {
    if (out == nullptr || candidates.empty()) {
        return false;
    }
    const std::vector<DiscoveredCore> ranked = RankCoreCandidates(candidates, has_auth_token);
    *out = ranked.front();
    return true;
}

// Pure helper: returns true iff IPv4 address (network byte order) is RFC1918
// (10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16) or CGNAT/Tailscale (100.64.0.0/10).
bool IsPrivateLanIpv4(uint32_t ip_be);

// Broadcasts {"type":"home_mate_discover"} on UDP `udp_port` (default 8933),
// collects valid `home_mate_beacon` replies across a short multi-Core window,
// and returns all discovered Cores sorted by connectability (highest first).
bool DiscoverCoresOnLan(uint16_t udp_port, uint32_t timeout_ms, bool has_auth_token,
                        std::vector<DiscoveredCore>* out);

// Convenience wrapper returning only the top-ranked discovered Core.
bool DiscoverCoreOnLan(uint16_t udp_port, uint32_t timeout_ms, bool has_auth_token,
                       DiscoveredCore* out);

}  // namespace hm

#endif  // HM_PROTOCOL_DISCOVERY_H_
