#include "printer_discovery.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace PrinterDiscovery {
namespace {

const cJSON* Item(const cJSON* json, const char* key) {
    return cJSON_GetObjectItemCaseSensitive(json, key);
}

std::string String(const cJSON* json, const char* key) {
    const auto* value = Item(json, key);
    return cJSON_IsString(value) ? value->valuestring : "";
}

bool ValidSerial(const std::string& serial) {
    auto alphanumeric = [](unsigned char ch) {
        return (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
    };
    return serial.size() >= 4 && serial.size() <= 64 &&
           alphanumeric(serial.front()) &&
           std::all_of(serial.begin(), serial.end(), [&](unsigned char ch) {
               return alphanumeric(ch) || ch == '_' || ch == '-';
           }) &&
           serial.find_first_not_of('0') != std::string::npos &&
           serial != "UNKNOWN" && serial != "NONE";
}

bool ValidMac(const std::string& mac) {
    if (mac.size() != 17 || mac == "00:00:00:00:00:00") return false;
    for (size_t i = 0; i < mac.size(); ++i) {
        if (i % 3 == 2 ? mac[i] != ':' : !std::isxdigit(static_cast<unsigned char>(mac[i]))) {
            return false;
        }
    }
    return true;
}

}  // namespace

std::optional<HostRange> ScanRange(uint32_t own_address, uint32_t netmask) {
    if (own_address == 0 || netmask == 0 || (own_address >> 24) == 127 ||
        (own_address >> 16) == 0xa9fe) {
        return std::nullopt;
    }
    const uint32_t mask = netmask | 0xffffff00;
    const uint32_t host_bits = ~mask;
    if ((host_bits & (host_bits + 1)) != 0) return std::nullopt;
    const uint32_t network = own_address & mask;
    const uint32_t broadcast = network | host_bits;
    if (host_bits >= 3) return HostRange{network + 1, broadcast - 1};
    return HostRange{network, broadcast};
}

bool IsMoonraker(const cJSON* response) {
    const auto* result = Item(response, "result");
    return !String(result, "moonraker_version").empty() &&
           !String(result, "api_version_string").empty() &&
           cJSON_IsBool(Item(result, "klippy_connected"));
}

std::string DeviceIdentity(const cJSON* system_info, const std::string& host,
                           const std::string& expected) {
    if (expected.rfind("mac:", 0) != 0) {
        auto serial = String(Item(system_info, "product_info"), "serial_number");
        const auto first = serial.find_first_not_of(" \t\r\n");
        if (first != std::string::npos) {
            serial = serial.substr(first, serial.find_last_not_of(" \t\r\n") - first + 1);
            std::transform(serial.begin(), serial.end(), serial.begin(), [](unsigned char ch) {
                return std::toupper(ch);
            });
            if (ValidSerial(serial)) return "serial:" + serial;
        }
        if (!expected.empty()) return {};
    }
    const auto* network = Item(system_info, "network");
    const cJSON* interface = nullptr;
    std::string only_mac;
    bool multiple_macs = false;
    cJSON_ArrayForEach(interface, network) {
        auto mac = String(interface, "mac_address");
        std::transform(mac.begin(), mac.end(), mac.begin(), [](unsigned char ch) {
            return std::tolower(ch);
        });
        if (!ValidMac(mac)) continue;
        const auto* addresses = Item(interface, "ip_addresses");
        const cJSON* address = nullptr;
        cJSON_ArrayForEach(address, addresses) {
            if (host == String(address, "address")) return "mac:" + mac;
        }
        if (!only_mac.empty() && only_mac != mac) multiple_macs = true;
        only_mac = std::move(mac);
    }
    return multiple_macs || only_mac.empty() ? "" : "mac:" + only_mac;
}

}  // namespace PrinterDiscovery
