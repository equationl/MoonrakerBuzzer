#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

#include <arpa/inet.h>
#include <esp_netif.h>
#include <netdb.h>

namespace PrinterAccessPolicy {

inline bool IsExternalAddress(uint32_t ip) {
    const uint8_t first = ip >> 24;
    const uint8_t second = (ip >> 16) & 0xff;
    if (first == 0 || first == 10 || first == 127 || first >= 224 ||
        (first == 100 && second >= 64 && second <= 127) ||
        (first == 169 && second == 254) ||
        (first == 172 && second >= 16 && second <= 31) ||
        (first == 192 && (second == 0 || second == 168)) ||
        (first == 198 && (second == 18 || second == 19))) {
        return false;
    }

    // Some deployments use public address space on a local network.
    auto* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t local{};
    if (netif && esp_netif_get_ip_info(netif, &local) == ESP_OK && local.netmask.addr) {
        const auto mask = ntohl(local.netmask.addr);
        if ((ip & mask) == (ntohl(local.ip.addr) & mask)) {
            return false;
        }
    }
    return true;
}

// Generic URL tools are separate from the dedicated Moonraker client. Do not
// let an arbitrary URL supplied by a voice tool reach any LAN device, even
// when the printer is offline, has changed IP, or is addressed by DNS name.
inline bool AllowsExternalUrl(std::string_view url) {
    const auto scheme_end = url.find("://");
    if (scheme_end == std::string_view::npos ||
        (url.substr(0, scheme_end) != "http" && url.substr(0, scheme_end) != "https") ||
        std::any_of(url.begin(), url.end(), [](unsigned char ch) {
            return ch <= 0x20 || ch == 0x7f || ch == '\\';
        })) {
        return false;
    }

    const auto authority_start = scheme_end + 3;
    const auto authority_end = url.find('/', authority_start);
    const auto authority = url.substr(authority_start, authority_end == std::string_view::npos
        ? std::string_view::npos : authority_end - authority_start);
    const auto colon = authority.find(':');
    const auto host = authority.substr(0, colon);
    if (host.empty() || !std::all_of(host.begin(), host.end(), [](unsigned char ch) {
            return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                (ch >= '0' && ch <= '9') || ch == '.' || ch == '-';
        })) {
        return false;
    }
    if (colon != std::string_view::npos) {
        const auto port = authority.substr(colon + 1);
        if (port.empty() || port.size() > 5 || !std::all_of(port.begin(), port.end(), [](unsigned char ch) {
                return ch >= '0' && ch <= '9';
            })) {
            return false;
        }
        unsigned value = 0;
        for (const char ch : port) value = value * 10 + (ch - '0');
        if (value == 0 || value > 65535) return false;
    }

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* addresses = nullptr;
    if (getaddrinfo(std::string(host).c_str(), nullptr, &hints, &addresses) != 0 || !addresses) {
        return false;
    }
    bool allowed = true;
    for (auto* entry = addresses; entry; entry = entry->ai_next) {
        if (entry->ai_family != AF_INET ||
            !IsExternalAddress(ntohl(reinterpret_cast<const sockaddr_in*>(entry->ai_addr)->sin_addr.s_addr))) {
            allowed = false;
            break;
        }
    }
    freeaddrinfo(addresses);
    return allowed;
}

}  // namespace PrinterAccessPolicy
