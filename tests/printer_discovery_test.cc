#include "printer_discovery.h"

#include <cassert>
#include <iostream>
#include <memory>

using namespace PrinterDiscovery;
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

Json Parse(const char* text) {
    Json json(cJSON_Parse(text), cJSON_Delete);
    assert(json);
    return json;
}

int main() {
    auto range = ScanRange(0xc0a80a66, 0xffff0000);
    assert(range && range->first == 0xc0a80a01 && range->last == 0xc0a80afe);
    range = ScanRange(0xc0a80a66, 0xffffffe0);
    assert(range && range->first == 0xc0a80a61 && range->last == 0xc0a80a7e);
    range = ScanRange(0xc0a80a66, 0xfffffffe);
    assert(range && range->first == 0xc0a80a66 && range->last == 0xc0a80a67);
    assert(!ScanRange(0, 0xffffff00));
    assert(!ScanRange(0xa9fe1234, 0xffff0000));

    // Moonraker being reachable and Klipper being ready are distinct.
    auto server = Parse(R"({"result":{"moonraker_version":"v0.9.3","api_version_string":"1.5.0","klippy_connected":false}})");
    assert(IsMoonraker(server.get()));
    assert(!IsMoonraker(Parse(R"({"result":{"klippy_connected":"true","moonraker_version":"1"}})").get()));

    const auto serial = Parse(R"({
      "product_info":{"serial_number":" u1-ab_123 "},
      "network":{
        "eth0":{"mac_address":"12:34:56:78:90:AB","ip_addresses":[{"address":"192.168.10.10"}]},
        "wlan0":{"mac_address":"aa:bb:cc:dd:ee:ff","ip_addresses":[{"address":"192.168.10.20"}]}
      }
    })");
    // DHCP address changes preserve the product identity.
    assert(DeviceIdentity(serial.get(), "192.168.10.10", "") == "serial:U1-AB_123");
    assert(DeviceIdentity(serial.get(), "192.168.10.20", "serial:U1-AB_123") == "serial:U1-AB_123");
    assert(DeviceIdentity(serial.get(), "192.168.10.20", "serial:OTHER") != "serial:OTHER");
    assert(DeviceIdentity(serial.get(), "192.168.10.20", "mac:aa:bb:cc:dd:ee:ff") == "mac:aa:bb:cc:dd:ee:ff");
    assert(DeviceIdentity(serial.get(), "192.168.10.99", "mac:aa:bb:cc:dd:ee:ff").empty());

    auto no_serial = Parse(R"({"product_info":{"serial_number":"UNKNOWN"},"network":{"wlan0":{"mac_address":"11:22:33:44:55:66","ip_addresses":[{"address":"192.168.10.30"}]}}})");
    assert(DeviceIdentity(no_serial.get(), "192.168.10.30", "") == "mac:11:22:33:44:55:66");
    assert(DeviceIdentity(no_serial.get(), "192.168.10.30", "serial:U1-1234").empty());
    assert(DeviceIdentity(Parse(R"({"product_info":{"serial_number":"000000"},"network":{"eth0":{"mac_address":"00:00:00:00:00:00"}}})").get(), "192.168.10.30", "").empty());

    std::cout << "printer_discovery tests passed\n";
}
