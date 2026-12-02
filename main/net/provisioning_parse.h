// SPDX-License-Identifier: AGPL-3.0-only
// Pure C++ host-testable SoftAP form parsing & validation helpers.

#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace hm {

inline bool HasControlChar(const std::string& s) {
    for (unsigned char c : s) {
        if (c < 0x20U || c == 0x7FU) {
            return true;
        }
    }
    return false;
}

inline bool IsValidCoreHost(const std::string& host) {
    if (host.empty()) {
        return true;  // empty means UDP LAN auto-discovery
    }
    if (host.size() > 128) {
        return false;
    }
    for (unsigned char c : host) {
        if (c <= 0x20U || c >= 0x7FU || c == '/' || c == '\\' || c == '@' || c == '?' ||
            c == '#') {
            return false;
        }
    }
    return true;
}

inline std::string UrlDecode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '+') {
            out.push_back(' ');
        } else if (in[i] == '%' && i + 2 < in.size() &&
                   std::isxdigit(static_cast<unsigned char>(in[i + 1])) &&
                   std::isxdigit(static_cast<unsigned char>(in[i + 2]))) {
            char hex[3] = {in[i + 1], in[i + 2], '\0'};
            const long byte = std::strtol(hex, nullptr, 16);
            // Strip embedded NUL bytes so C-string NVS/Wi-Fi APIs never truncate silently.
            if (byte > 0 && byte <= 0xFF) {
                out.push_back(static_cast<char>(byte));
            }
            i += 2;
        } else if (in[i] != '\0') {
            out.push_back(in[i]);
        }
    }
    return out;
}

inline bool ParsePortString(const std::string& raw, uint16_t* out_port) {
    if (raw.empty() || out_port == nullptr || raw.size() > 5) {
        return false;
    }
    uint32_t value = 0;
    for (char c : raw) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            return false;
        }
        value = value * 10U + static_cast<uint32_t>(c - '0');
        if (value > 65535U) {
            return false;
        }
    }
    if (value == 0U) {
        return false;
    }
    *out_port = static_cast<uint16_t>(value);
    return true;
}

inline std::string ParseFormField(const std::string& body, const std::string& key) {
    const std::string prefix = key + "=";
    size_t pos = 0;
    while (pos < body.size()) {
        size_t amp = body.find('&', pos);
        if (amp == std::string::npos) amp = body.size();
        if (body.compare(pos, prefix.size(), prefix) == 0) {
            return UrlDecode(body.substr(pos + prefix.size(), amp - pos - prefix.size()));
        }
        pos = amp + 1;
    }
    return {};
}

// Returns nullptr if valid, or a short static HTTP 400 error message if rejected.
inline const char* ValidateProvisioningFields(const std::string& wifi_ssid,
                                              const std::string& wifi_psk,
                                              const std::string& core_host,
                                              const std::string& auth_token,
                                              const std::string& wake_keyword) {
    if (wifi_ssid.empty() || wifi_ssid.size() > 32 || HasControlChar(wifi_ssid)) {
        return "SSID must be 1..32 bytes without control characters";
    }
    if (wifi_psk.size() > 64 || HasControlChar(wifi_psk)) {
        return "Wi-Fi password exceeds 64 bytes or contains control characters";
    }
    if (!IsValidCoreHost(core_host)) {
        return "Invalid core_host";
    }
    if (auth_token.size() > 256 || HasControlChar(auth_token)) {
        return "Invalid auth_token";
    }
    if (wake_keyword.size() > 64 || HasControlChar(wake_keyword)) {
        return "Invalid wake_keyword";
    }
    return nullptr;
}

}  // namespace hm
