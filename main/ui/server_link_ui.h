// SPDX-License-Identifier: AGPL-3.0-only
// Three-state top-bar link visual summary (Online / Standby / Offline).

#ifndef HM_UI_SERVER_LINK_UI_H_
#define HM_UI_SERVER_LINK_UI_H_

#include <cstdint>

namespace hm {

enum class ServerLinkVisual : uint8_t {
    kOffline = 0,
    kStandby = 1,
    kOnline = 2,
};

inline ServerLinkVisual ResolveServerLinkVisual(bool wifi_connected,
                                                bool core_link_up,
                                                bool core_discovered) {
    if (core_link_up) {
        return ServerLinkVisual::kOnline;
    }
    if (wifi_connected && core_discovered) {
        return ServerLinkVisual::kStandby;
    }
    return ServerLinkVisual::kOffline;
}

inline const char* ServerLinkText(ServerLinkVisual state) {
    switch (state) {
        case ServerLinkVisual::kOnline:
            return "在线";
        case ServerLinkVisual::kStandby:
            return "待机";
        case ServerLinkVisual::kOffline:
        default:
            return "离线";
    }
}

inline uint32_t ServerLinkDotColor(ServerLinkVisual state) {
    switch (state) {
        case ServerLinkVisual::kOnline:
        case ServerLinkVisual::kStandby:
            return 0x30D158;  // green (breathing only when kOnline)
        case ServerLinkVisual::kOffline:
        default:
            return 0x8A8F8D;  // muted gray
    }
}

inline uint32_t ServerLinkTextColor(ServerLinkVisual state) {
    switch (state) {
        case ServerLinkVisual::kOnline:
        case ServerLinkVisual::kStandby:
            return 0x202B2D;  // dark ink
        case ServerLinkVisual::kOffline:
        default:
            return 0x8A8F8D;  // muted gray
    }
}

inline bool ServerLinkDotBreathing(ServerLinkVisual state) {
    return state == ServerLinkVisual::kOnline;
}

inline uint8_t ServerLinkAvatarOpacity(ServerLinkVisual state, bool muted) {
    if (muted) {
        return 77;  // ~30%
    }
    switch (state) {
        case ServerLinkVisual::kOnline:
            return 255;  // LV_OPA_COVER
        case ServerLinkVisual::kStandby:
            return 204;  // ~80%
        case ServerLinkVisual::kOffline:
        default:
            return 102;  // ~40%
    }
}

}  // namespace hm

#endif  // HM_UI_SERVER_LINK_UI_H_
