#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include <cJSON.h>

namespace PrinterDiscovery {

struct HostRange {
    uint32_t first;
    uint32_t last;
};

// IPv4 address and mask in host byte order. Like KlipperNoti, limit a
// larger network to the /24 containing the current Wi-Fi address.
std::optional<HostRange> ScanRange(uint32_t own_address, uint32_t netmask);
bool IsMoonraker(const cJSON* response);
std::string DeviceIdentity(const cJSON* system_info, const std::string& host,
                           const std::string& expected);

enum class AddressState {
    Unreachable, Present, AuthRequired, DifferentPrinter
};

struct AddressCheck {
    AddressState state = AddressState::Unreachable;
    std::string identity;
};

struct Candidate {
    std::string address;
    std::string identity;
};

AddressCheck CheckAddress(const std::string& address, const std::string& api_key,
                          const std::string& expected_identity);
std::optional<Candidate> Find(const std::string& preferred_address,
                              const std::string& expected_identity,
                              const std::function<bool()>& keep_scanning);

}  // namespace PrinterDiscovery
