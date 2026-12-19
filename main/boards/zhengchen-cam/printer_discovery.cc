#include "printer_discovery.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <memory>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <fcntl.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

namespace PrinterDiscovery {
namespace {

constexpr char kTag[] = "PrinterDiscovery";
constexpr size_t kParallelSockets = 5;
constexpr int64_t kConnectTimeoutUs = 400000;
constexpr int kHttpTimeoutMs = 1500;
constexpr size_t kInfoLimit = 16 * 1024;
constexpr size_t kIdentityLimit = 64 * 1024;

using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

struct HttpResponse {
    int status = 0;
    std::string body;
};

struct ResponseBuffer {
    size_t limit;
    bool overflow = false;
    std::string body;
};

esp_err_t HttpEvent(esp_http_client_event_t* event) {
    if (event->event_id == HTTP_EVENT_ON_DATA && event->data_len > 0) {
        auto* buffer = static_cast<ResponseBuffer*>(event->user_data);
        if (!buffer->overflow && buffer->body.size() + event->data_len <= buffer->limit) {
            try {
                buffer->body.append(static_cast<const char*>(event->data), event->data_len);
            } catch (const std::bad_alloc&) {
                buffer->overflow = true;
            }
        } else {
            buffer->overflow = true;
        }
    }
    return ESP_OK;
}

enum class ReadEndpoint { ServerInfo, SystemInfo };

HttpResponse Get(const std::string& address, ReadEndpoint endpoint, const std::string& api_key, size_t limit) {
    const char* path = endpoint == ReadEndpoint::ServerInfo ? "/server/info" : "/machine/system_info";
    std::string url = "http://" + address + path;
    ResponseBuffer buffer{limit};
    esp_http_client_config_t config = {};
    config.url = url.c_str();
    config.method = HTTP_METHOD_GET;
    config.timeout_ms = kHttpTimeoutMs;
    config.disable_auto_redirect = true;
    config.buffer_size = 1024;
    config.buffer_size_tx = 1024;
    config.event_handler = HttpEvent;
    config.user_data = &buffer;
    auto client = esp_http_client_init(&config);
    if (!client) return {};
    esp_http_client_set_header(client, "Accept", "application/json");
    esp_http_client_set_header(client, "Connection", "close");
    if (!api_key.empty()) esp_http_client_set_header(client, "X-Api-Key", api_key.c_str());
    auto err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (status == 401 || status == 403) return {status, {}};
    if (err != ESP_OK || buffer.overflow) return {};
    return {status, std::move(buffer.body)};
}

std::string HostAddress(uint32_t host, int port = 80) {
    in_addr addr{htonl(host)};
    char ip[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &addr, ip, sizeof(ip));
    if (port == 80) return ip;
    return std::string(ip) + ":" + std::to_string(port);
}

int AddressPort(const std::string& address) {
    auto colon = address.find(':');
    return colon == std::string::npos ? 80 : std::atoi(address.c_str() + colon + 1);
}

struct PendingSocket {
    int fd = -1;
    uint32_t host = 0;

    ~PendingSocket() { Close(); }
    void Close() {
        if (fd >= 0) close(fd);
        fd = -1;
    }
};

// Probe only a handful of TCP sockets concurrently. Moonraker JSON is
// fetched only from open ports, keeping both heap usage and radio load
// small enough to coexist with the voice service.
std::optional<Candidate> ScanPort(HostRange range, uint32_t own, int port,
                                 const std::string& expected,
                                 const std::function<bool()>& keep_scanning) {
    uint64_t cursor = range.first;
    int socket_retries = 0;
    while (cursor <= range.last && keep_scanning()) {
        std::array<PendingSocket, kParallelSockets> pending;
        std::array<uint32_t, kParallelSockets> open_hosts{};
        size_t open_count = 0;
        size_t count = 0;
        bool sockets_busy = false;
        // Each batch has a fixed number of attempts, including immediate
        // connection refusals, so the monitor can service other events.
        for (size_t i = 0; i < pending.size() && cursor <= range.last; ++i) {
            if (cursor == own) {
                ++cursor;
                continue;
            }
            auto& socket = pending[count];
            socket.fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (socket.fd < 0) {
                sockets_busy = true;
                break;
            }
            socket.host = static_cast<uint32_t>(cursor++);
            int flags = fcntl(socket.fd, F_GETFL, 0);
            if (flags < 0 || fcntl(socket.fd, F_SETFL, flags | O_NONBLOCK) < 0) {
                socket.Close();
                continue;
            }
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(socket.host);
            addr.sin_port = htons(port);
            if (connect(socket.fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
                open_hosts[open_count++] = socket.host;
                socket.Close();
            } else if (errno == EINPROGRESS || errno == EWOULDBLOCK) {
                ++count;
            } else {
                socket.Close();
            }
        }
        if (sockets_busy && count == 0 && open_count == 0) {
            if (++socket_retries >= 4) return std::nullopt;
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        socket_retries = 0;

        int64_t deadline = esp_timer_get_time() + kConnectTimeoutUs;
        while (keep_scanning()) {
            fd_set writable, errors;
            FD_ZERO(&writable);
            FD_ZERO(&errors);
            int highest = -1;
            for (const auto& socket : pending) {
                if (socket.fd < 0) continue;
                FD_SET(socket.fd, &writable);
                FD_SET(socket.fd, &errors);
                highest = std::max(highest, socket.fd);
            }
            int64_t remaining = deadline - esp_timer_get_time();
            if (highest < 0 || remaining <= 0) break;
            timeval timeout{static_cast<long>(remaining / 1000000), static_cast<long>(remaining % 1000000)};
            if (select(highest + 1, nullptr, &writable, &errors, &timeout) <= 0) break;
            for (auto& socket : pending) {
                if (socket.fd < 0 || (!FD_ISSET(socket.fd, &writable) && !FD_ISSET(socket.fd, &errors))) continue;
                int error = 0;
                socklen_t size = sizeof(error);
                if (getsockopt(socket.fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0) {
                    open_hosts[open_count++] = socket.host;
                }
                socket.Close();
            }
        }
        for (auto& socket : pending) socket.Close();
        for (size_t i = 0; i < open_count && keep_scanning(); ++i) {
            auto address = HostAddress(open_hosts[i], port);
            // Never forward a saved API key when probing unknown endpoints.
            auto check = CheckAddress(address, "", expected);
            if (check.state == AddressState::Present &&
                (expected.empty() || check.identity == expected)) {
                return Candidate{std::move(address), std::move(check.identity)};
            }
        }
        vTaskDelay(1);
    }
    return std::nullopt;
}

}  // namespace

AddressCheck CheckAddress(const std::string& address, const std::string& api_key,
                          const std::string& expected_identity) {
    auto info = Get(address, ReadEndpoint::ServerInfo, api_key, kInfoLimit);
    if (info.status == 401 || info.status == 403) return {AddressState::AuthRequired, ""};
    if (info.status != 200) return {};
    {
        Json json(cJSON_ParseWithLength(info.body.data(), info.body.size()), cJSON_Delete);
        if (!IsMoonraker(json.get())) return {};
    }
    info.body.clear();
    auto system = Get(address, ReadEndpoint::SystemInfo, api_key, kIdentityLimit);
    std::string identity;
    if (system.status == 200) {
        Json json(cJSON_ParseWithLength(system.body.data(), system.body.size()), cJSON_Delete);
        auto* result = cJSON_GetObjectItemCaseSensitive(json.get(), "result");
        auto* system_info = cJSON_GetObjectItemCaseSensitive(result, "system_info");
        identity = DeviceIdentity(system_info, address.substr(0, address.find(':')), expected_identity);
    }
    if (!expected_identity.empty() && !identity.empty() && identity != expected_identity) {
        return {AddressState::DifferentPrinter, std::move(identity)};
    }
    return {AddressState::Present, std::move(identity)};
}

std::optional<Candidate> Find(const std::string& preferred_address, const std::string& expected_identity,
                              const std::function<bool()>& keep_scanning) {
    auto* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip{};
    if (!netif || esp_netif_get_ip_info(netif, &ip) != ESP_OK) return std::nullopt;
    const uint32_t own = ntohl(ip.ip.addr);
    auto range = ScanRange(own, ntohl(ip.netmask.addr));
    if (!range) return std::nullopt;
    std::vector<int> ports;
    int preferred_port = AddressPort(preferred_address);
    if (preferred_port > 0 && preferred_port != 80 && preferred_port != 7125) ports.push_back(preferred_port);
    ports.push_back(80);
    ports.push_back(7125);
    ESP_LOGI(kTag, "Searching Moonraker in %s - %s", HostAddress(range->first).c_str(),
             HostAddress(range->last).c_str());
    for (int port : ports) {
        if (!keep_scanning()) break;
        if (auto candidate = ScanPort(*range, own, port, expected_identity, keep_scanning)) {
            return candidate;
        }
    }
    return std::nullopt;
}

}  // namespace PrinterDiscovery
