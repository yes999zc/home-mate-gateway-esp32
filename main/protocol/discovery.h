// SPDX-License-Identifier: AGPL-3.0-only
// UDP :8933 LAN auto-discovery for hm-core (source-IP pinned, private-LAN validated).

#ifndef HM_PROTOCOL_DISCOVERY_H_
#define HM_PROTOCOL_DISCOVERY_H_

#include <cstdint>
#include <string>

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

// Pure helper: returns true iff IPv4 address (network byte order) is RFC1918
// (10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16) or CGNAT/Tailscale (100.64.0.0/10).
bool IsPrivateLanIpv4(uint32_t ip_be);

// Broadcasts {"type":"home_mate_discover"} on UDP `udp_port` (default 8933)
// and waits up to `timeout_ms` for a valid `home_mate_beacon` from a LAN Core.
bool DiscoverCoreOnLan(uint16_t udp_port, uint32_t timeout_ms, DiscoveredCore* out);

}  // namespace hm

#endif  // HM_PROTOCOL_DISCOVERY_H_
