#include "printer_monitor.h"
#include "printer_discovery.h"

#include "application.h"
#include "board.h"
#include "display.h"
#include "mcp_server.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

#include <esp_log.h>
#include <esp_timer.h>
#include <esp_websocket_client.h>
#include <nvs.h>

namespace {

constexpr char kTag[] = "PrinterMonitor";
constexpr char kNamespace[] = "printer";
constexpr char kConfigKey[] = "config";
constexpr int64_t kConnectTimeoutMs = 10000;
constexpr int64_t kRpcTimeoutMs = 8000;
constexpr int64_t kStatusIntervalMs = 10000;
constexpr int64_t kHistoryIntervalMs = 30000;
constexpr int64_t kDiscoveryIntervalMs = 60000;
constexpr int kHistoryPageSize = 2;
constexpr size_t kMaxMessageSize = 64 * 1024;
constexpr size_t kMaxInboxSize = 96 * 1024;
constexpr size_t kMaxInboxMessages = 48;
constexpr size_t kMaxPendingSounds = 32;

constexpr char kObjects[] = R"JSON({"print_stats":["state","filename","message","exception","print_duration","info"],"webhooks":["state","state_message"],"virtual_sdcard":["progress"],"toolhead":["extruder"],"heater_bed":["temperature","target"],"extruder":["temperature","target"],"extruder1":["temperature","target"],"extruder2":["temperature","target"],"extruder3":["temperature","target"],"filament_feed left":["extruder0","extruder1"],"filament_feed right":["extruder2","extruder3"]})JSON";

using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

int64_t NowMs() {
    return esp_timer_get_time() / 1000;
}

const cJSON* Item(const cJSON* root, const char* key) {
    return cJSON_GetObjectItemCaseSensitive(root, key);
}

std::string String(const cJSON* root, const char* key) {
    const auto* value = Item(root, key);
    return cJSON_IsString(value) ? value->valuestring : "";
}

std::string PrintJson(const cJSON* root) {
    char* text = cJSON_PrintUnformatted(root);
    if (!text) {
        return {};
    }
    std::string result(text);
    cJSON_free(text);
    return result;
}

bool NormalizeAddress(std::string address, std::string& normalized) {
    const auto first = address.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        normalized.clear();
        return true;
    }
    address = address.substr(first, address.find_last_not_of(" \t\r\n") - first + 1);
    if (address.starts_with("http://")) address.erase(0, 7);
    if (address.starts_with("ws://")) address.erase(0, 5);
    if (address.ends_with("/")) address.pop_back();
    if (address.ends_with("/websocket")) address.erase(address.size() - 10);
    if (address.empty() || address.size() > 128) {
        return false;
    }
    const auto colon = address.find(':');
    auto host = address.substr(0, colon);
    if (host.empty() || !std::all_of(host.begin(), host.end(), [](unsigned char ch) {
            return std::isalnum(ch) || ch == '.' || ch == '-';
        })) {
        return false;
    }
    if (colon != std::string::npos) {
        auto port = address.substr(colon + 1);
        if (port.empty() || port.size() > 5 ||
            !std::all_of(port.begin(), port.end(), [](unsigned char ch) { return std::isdigit(ch); }) ||
            std::strtoul(port.c_str(), nullptr, 10) == 0 || std::strtoul(port.c_str(), nullptr, 10) > 65535) {
            return false;
        }
    }
    normalized = std::move(address);
    return true;
}

bool ValidApiKey(const std::string& key) {
    return key.size() <= 128 && std::all_of(key.begin(), key.end(), [](unsigned char ch) {
        return ch >= 0x21 && ch <= 0x7e;
    });
}

extern const char started_start[] asm("_binary_printer_started_ogg_start");
extern const char started_end[] asm("_binary_printer_started_ogg_end");
extern const char paused_start[] asm("_binary_printer_paused_ogg_start");
extern const char paused_end[] asm("_binary_printer_paused_ogg_end");
extern const char resumed_start[] asm("_binary_printer_resumed_ogg_start");
extern const char resumed_end[] asm("_binary_printer_resumed_ogg_end");
extern const char completed_start[] asm("_binary_printer_completed_ogg_start");
extern const char completed_end[] asm("_binary_printer_completed_ogg_end");
extern const char cancelled_start[] asm("_binary_printer_cancelled_ogg_start");
extern const char cancelled_end[] asm("_binary_printer_cancelled_ogg_end");
extern const char error_start[] asm("_binary_printer_error_ogg_start");
extern const char error_end[] asm("_binary_printer_error_ogg_end");
extern const char offline_start[] asm("_binary_printer_offline_ogg_start");
extern const char offline_end[] asm("_binary_printer_offline_ogg_end");
extern const char filament_loaded_start[] asm("_binary_printer_filament_loaded_ogg_start");
extern const char filament_loaded_end[] asm("_binary_printer_filament_loaded_ogg_end");
extern const char filament_unloaded_start[] asm("_binary_printer_filament_unloaded_ogg_start");
extern const char filament_unloaded_end[] asm("_binary_printer_filament_unloaded_ogg_end");

extern const char original_started_start[] asm("_binary_printer_original_started_ogg_start");
extern const char original_started_end[] asm("_binary_printer_original_started_ogg_end");
extern const char original_paused_start[] asm("_binary_printer_original_paused_ogg_start");
extern const char original_paused_end[] asm("_binary_printer_original_paused_ogg_end");
extern const char original_resumed_start[] asm("_binary_printer_original_resumed_ogg_start");
extern const char original_resumed_end[] asm("_binary_printer_original_resumed_ogg_end");
extern const char original_completed_start[] asm("_binary_printer_original_completed_ogg_start");
extern const char original_completed_end[] asm("_binary_printer_original_completed_ogg_end");
extern const char original_cancelled_start[] asm("_binary_printer_original_cancelled_ogg_start");
extern const char original_cancelled_end[] asm("_binary_printer_original_cancelled_ogg_end");
extern const char original_error_start[] asm("_binary_printer_original_error_ogg_start");
extern const char original_error_end[] asm("_binary_printer_original_error_ogg_end");
extern const char original_offline_start[] asm("_binary_printer_original_offline_ogg_start");
extern const char original_offline_end[] asm("_binary_printer_original_offline_ogg_end");
extern const char original_online_start[] asm("_binary_printer_original_online_ogg_start");
extern const char original_online_end[] asm("_binary_printer_original_online_ogg_end");
extern const char original_filament_loaded_start[] asm("_binary_printer_original_filament_loaded_ogg_start");
extern const char original_filament_loaded_end[] asm("_binary_printer_original_filament_loaded_ogg_end");
extern const char original_filament_unloaded_start[] asm("_binary_printer_original_filament_unloaded_ogg_start");
extern const char original_filament_unloaded_end[] asm("_binary_printer_original_filament_unloaded_ogg_end");

std::string_view SoundBytes(const char* start, const char* end) {
    return {start, static_cast<size_t>(end - start)};
}

std::string_view Sound(PrinterAlert alert, PrinterSoundScheme scheme) {
    const bool original = scheme == PrinterSoundScheme::Original;
    switch (alert) {
        case PrinterAlert::Started:
            return original ? SoundBytes(original_started_start, original_started_end) : SoundBytes(started_start, started_end);
        case PrinterAlert::Paused:
            return original ? SoundBytes(original_paused_start, original_paused_end) : SoundBytes(paused_start, paused_end);
        case PrinterAlert::Resumed:
            return original ? SoundBytes(original_resumed_start, original_resumed_end) : SoundBytes(resumed_start, resumed_end);
        case PrinterAlert::Online:
            return original ? SoundBytes(original_online_start, original_online_end) : SoundBytes(resumed_start, resumed_end);
        case PrinterAlert::Completed:
            return original ? SoundBytes(original_completed_start, original_completed_end) : SoundBytes(completed_start, completed_end);
        case PrinterAlert::Cancelled:
            return original ? SoundBytes(original_cancelled_start, original_cancelled_end) : SoundBytes(cancelled_start, cancelled_end);
        case PrinterAlert::Error:
            return original ? SoundBytes(original_error_start, original_error_end) : SoundBytes(error_start, error_end);
        case PrinterAlert::Offline:
            return original ? SoundBytes(original_offline_start, original_offline_end) : SoundBytes(offline_start, offline_end);
        case PrinterAlert::FilamentLoaded:
            return original ? SoundBytes(original_filament_loaded_start, original_filament_loaded_end) : SoundBytes(filament_loaded_start, filament_loaded_end);
        case PrinterAlert::FilamentUnloaded:
            return original ? SoundBytes(original_filament_unloaded_start, original_filament_unloaded_end) : SoundBytes(filament_unloaded_start, filament_unloaded_end);
    }
    return {};
}

// All client creation, sends and teardown happen on the monitor task. The
// websocket event task only assembles and queues bounded text messages.
class MoonrakerSocket {
public:
    enum class ReadMethod { QueryObjects, SubscribeObjects, ListHistory };

    ~MoonrakerSocket() { Close(); }

    bool Open(const std::string& address, const std::string& api_key) {
        Close();
        std::string uri = "ws://" + address + "/websocket";
        std::string headers = api_key.empty() ? "" : "X-Api-Key: " + api_key + "\r\n";
        esp_websocket_client_config_t config = {};
        config.uri = uri.c_str();
        config.headers = headers.empty() ? nullptr : headers.c_str();
        config.disable_auto_reconnect = true;
        config.task_name = "moonraker_ws";
        config.task_prio = 2;
        config.task_stack = 5120;
        config.buffer_size = 2048;
        config.network_timeout_ms = 5000;
        config.ping_interval_sec = 10;
        config.pingpong_timeout_sec = 8;
        client_ = esp_websocket_client_init(&config);
        if (!client_) {
            return false;
        }
        if (esp_websocket_register_events(client_, WEBSOCKET_EVENT_ANY, EventHandler, this) != ESP_OK ||
            esp_websocket_client_start(client_) != ESP_OK) {
            Close();
            return false;
        }
        return true;
    }

    void Close() {
        if (client_) {
            esp_websocket_client_destroy(client_);
            client_ = nullptr;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        connected_ = false;
        failed_ = false;
        receiving_text_ = false;
        std::string().swap(fragment_);
        std::vector<std::string>().swap(messages_);
        inbox_bytes_ = 0;
    }

    bool IsOpen() const { return client_ != nullptr; }

    struct Inbox {
        bool connected = false;
        bool failed = false;
        std::vector<std::string> messages;
    };

    Inbox Read() {
        std::lock_guard<std::mutex> lock(mutex_);
        Inbox result;
        result.connected = connected_;
        result.failed = failed_;
        result.messages.swap(messages_);
        inbox_bytes_ = 0;
        return result;
    }

    bool SendReadRequest(ReadMethod method, int id, const std::string& params) {
        const char* name;
        switch (method) {
            case ReadMethod::QueryObjects: name = "printer.objects.query"; break;
            case ReadMethod::SubscribeObjects: name = "printer.objects.subscribe"; break;
            case ReadMethod::ListHistory: name = "server.history.list"; break;
            default: return false;
        }
        const std::string text = std::string("{\"jsonrpc\":\"2.0\",\"method\":\"") + name +
            "\",\"id\":" + std::to_string(id) + ",\"params\":" + params + "}";
        return client_ && esp_websocket_client_send_text(client_, text.data(), text.size(),
                    pdMS_TO_TICKS(1500)) == static_cast<int>(text.size());
    }

private:
    static void EventHandler(void* arg, esp_event_base_t, int32_t event, void* data) {
        auto* socket = static_cast<MoonrakerSocket*>(arg);
        std::lock_guard<std::mutex> lock(socket->mutex_);
        if (event == WEBSOCKET_EVENT_CONNECTED) {
            socket->connected_ = true;
        } else if (event == WEBSOCKET_EVENT_DISCONNECTED || event == WEBSOCKET_EVENT_CLOSED ||
                   event == WEBSOCKET_EVENT_ERROR || event == WEBSOCKET_EVENT_FINISH) {
            socket->failed_ = true;
        } else if (event == WEBSOCKET_EVENT_DATA) {
            try {
                socket->Receive(*static_cast<esp_websocket_event_data_t*>(data));
            } catch (const std::bad_alloc&) {
                socket->failed_ = true;
            }
        }
    }

    void Receive(const esp_websocket_event_data_t& data) {
        // The client may deliver a text frame in several chunks. A
        // continuation frame (opcode 0) is part of the same JSON message.
        if (data.op_code == 0x1 && data.payload_offset == 0) {
            fragment_.clear();
            receiving_text_ = true;
        }
        if (data.op_code != 0x1 && data.op_code != 0x0) {
            return;
        }
        if (!receiving_text_ || data.data_len < 0) {
            return;
        }
        if (fragment_.size() + static_cast<size_t>(data.data_len) > kMaxMessageSize) {
            ESP_LOGW(kTag, "Moonraker message exceeds receive limit");
            receiving_text_ = false;
            fragment_.clear();
            return;
        }
        if (data.data_len > 0) {
            fragment_.append(data.data_ptr, data.data_len);
        }
        if (data.fin && data.payload_offset + data.data_len == data.payload_len) {
            receiving_text_ = false;
            if (messages_.size() >= kMaxInboxMessages || inbox_bytes_ + fragment_.size() > kMaxInboxSize) {
                // Resubscribe and catch up history if processing fell behind.
                failed_ = true;
                fragment_.clear();
                return;
            }
            inbox_bytes_ += fragment_.size();
            messages_.push_back(std::move(fragment_));
            fragment_.clear();
        }
    }

    esp_websocket_client_handle_t client_ = nullptr;
    std::mutex mutex_;
    bool connected_ = false;
    bool failed_ = false;
    bool receiving_text_ = false;
    size_t inbox_bytes_ = 0;
    std::string fragment_;
    std::vector<std::string> messages_;
};

// A session has at most one status RPC and one history RPC in flight.
// Unique IDs keep late replies from an old request from reviving stale state.
class MoonrakerSession {
public:
    bool IsOpen() const { return socket_.IsOpen(); }

    bool Open(const std::string& address, const std::string& key, int64_t now_ms) {
        connected_ = subscribed_ = false;
        status_id_ = history_id_ = 0;
        last_event_time_ = -1;
        connect_deadline_ = now_ms + kConnectTimeoutMs;
        return socket_.Open(address, key);
    }

    void Close() { socket_.Close(); }

    bool Poll(PrinterState& printer, int64_t now_ms) {
        auto inbox = socket_.Read();
        if (inbox.failed) {
            return false;
        }
        if (!connected_) {
            if (!inbox.connected) {
                return now_ms < connect_deadline_;
            }
            connected_ = true;
            next_status_ = next_history_ = now_ms;
            ESP_LOGI(kTag, "Moonraker websocket connected");
        }
        for (const auto& message : inbox.messages) {
            HandleMessage(message, printer, now_ms);
        }
        if (status_id_ && now_ms >= status_deadline_) {
            ESP_LOGW(kTag, "Moonraker status request timed out");
            return false;
        }
        if (history_id_ && now_ms >= history_deadline_) {
            ESP_LOGW(kTag, "Moonraker history request timed out");
            history_id_ = 0;
            printer.HistoryUnavailable();
            next_history_ = now_ms + kHistoryIntervalMs;
        }
        if (!status_id_ && now_ms >= next_status_ && !RequestStatus(now_ms)) {
            return false;
        }
        if (!history_id_ && now_ms >= next_history_ && !RequestHistory(printer, now_ms)) {
            return false;
        }
        return true;
    }

private:
    bool RequestStatus(int64_t now_ms) {
        status_id_ = ++request_id_;
        status_deadline_ = now_ms + kRpcTimeoutMs;
        const auto method = subscribed_ ? MoonrakerSocket::ReadMethod::QueryObjects
                                        : MoonrakerSocket::ReadMethod::SubscribeObjects;
        return socket_.SendReadRequest(method, status_id_, std::string("{\"objects\":") + kObjects + "}");
    }

    bool RequestHistory(const PrinterState& printer, int64_t now_ms) {
        history_id_ = ++request_id_;
        history_deadline_ = now_ms + kRpcTimeoutMs;
        Json params(cJSON_CreateObject(), cJSON_Delete);
        cJSON_AddNumberToObject(params.get(), "limit", kHistoryPageSize);
        cJSON_AddStringToObject(params.get(), "order", printer.HasHistoryBaseline() ? "asc" : "desc");
        if (printer.HasHistoryBaseline()) {
            cJSON_AddNumberToObject(params.get(), "since", printer.HistoryCursor());
        }
        const auto encoded = PrintJson(params.get());
        return !encoded.empty() && socket_.SendReadRequest(MoonrakerSocket::ReadMethod::ListHistory, history_id_, encoded);
    }

    void ApplyStatus(PrinterState& printer, const cJSON* status, const cJSON* event_time,
                     bool snapshot, int64_t now_ms) {
        if (!cJSON_IsObject(status)) {
            printer.Unavailable("Klipper 未返回状态", now_ms);
            subscribed_ = false;
            next_status_ = now_ms + 3000;
            return;
        }
        if (cJSON_IsNumber(event_time)) {
            if (subscribed_ && event_time->valuedouble < last_event_time_) {
                return;
            }
            last_event_time_ = event_time->valuedouble;
        }
        bool was_printing = printer.Reading().IsPrinting();
        subscribed_ = printer.ObserveStatus(status, snapshot, now_ms);
        if (was_printing && !printer.Reading().IsPrinting() && subscribed_) {
            next_history_ = std::min(next_history_, now_ms);
        }
        next_status_ = now_ms + (subscribed_ ? kStatusIntervalMs : 3000);
    }

    void HandleMessage(const std::string& message, PrinterState& printer, int64_t now_ms) {
        Json root(cJSON_ParseWithLength(message.data(), message.size()), cJSON_Delete);
        if (!cJSON_IsObject(root.get())) {
            return;
        }
        const auto* id = Item(root.get(), "id");
        const auto* result = Item(root.get(), "result");
        if (cJSON_IsNumber(id) && status_id_ && id->valueint == status_id_) {
            status_id_ = 0;
            if (Item(root.get(), "error")) {
                auto error = String(Item(root.get(), "error"), "message");
                printer.Unavailable(error.empty() ? "Moonraker 状态查询失败" : error, now_ms);
                subscribed_ = false;
                next_status_ = now_ms + 3000;
            } else {
                ApplyStatus(printer, Item(result, "status"), Item(result, "eventtime"), true, now_ms);
            }
            return;
        }
        if (cJSON_IsNumber(id) && history_id_ && id->valueint == history_id_) {
            history_id_ = 0;
            const auto* jobs = Item(result, "jobs");
            bool advanced = printer.ObserveHistoryPage(jobs, now_ms);
            next_history_ = advanced && cJSON_GetArraySize(jobs) >= kHistoryPageSize
                                ? now_ms : now_ms + kHistoryIntervalMs;
            return;
        }

        auto method = String(root.get(), "method");
        const auto* params = Item(root.get(), "params");
        const auto* first = cJSON_GetArrayItem(params, 0);
        if (method == "notify_status_update" && subscribed_) {
            ApplyStatus(printer, first, cJSON_GetArrayItem(params, 1), false, now_ms);
        } else if (method == "notify_history_changed") {
            printer.ObserveHistoryEvent(first, now_ms);
            next_history_ = std::min(next_history_, now_ms + 1000);
        } else if (method == "notify_exception_notification") {
            printer.ObserveException(first, now_ms);
        } else if (method == "notify_exception_status" &&
                   cJSON_IsArray(Item(first, "exceptions")) &&
                   cJSON_GetArraySize(Item(first, "exceptions")) == 0) {
            printer.ClearException();
        } else if (method == "notify_klippy_shutdown" || method == "notify_klippy_disconnected" ||
                   method == "notify_klippy_ready") {
            printer.Unavailable("等待 Klipper 状态恢复", now_ms);
            subscribed_ = false;
            last_event_time_ = -1;
            status_id_ = 0;
            next_status_ = now_ms;
            next_history_ = now_ms;
        }
    }

    MoonrakerSocket socket_;
    bool connected_ = false;
    bool subscribed_ = false;
    int request_id_ = 0;
    int status_id_ = 0;
    int history_id_ = 0;
    int64_t connect_deadline_ = 0;
    int64_t status_deadline_ = 0;
    int64_t history_deadline_ = 0;
    int64_t next_status_ = 0;
    int64_t next_history_ = 0;
    double last_event_time_ = -1;
};

}  // namespace

PrinterMonitor& PrinterMonitor::GetInstance() {
    static PrinterMonitor instance;
    return instance;
}

PrinterMonitor::PrinterMonitor() {
    nvs_handle_t nvs;
    if (nvs_open(kNamespace, NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    size_t length = 0;
    if (nvs_get_str(nvs, kConfigKey, nullptr, &length) == ESP_OK && length > 0 && length <= 1024) {
        std::string encoded(length, '\0');
        if (nvs_get_str(nvs, kConfigKey, encoded.data(), &length) == ESP_OK) {
            Json saved(cJSON_Parse(encoded.c_str()), cJSON_Delete);
            NormalizeAddress(String(saved.get(), "address"), config_.address);
            auto key = String(saved.get(), "api_key");
            if (ValidApiKey(key)) config_.api_key = std::move(key);
            config_.identity = String(saved.get(), "identity");
            config_.alerts_enabled = !cJSON_IsFalse(Item(saved.get(), "alerts_enabled"));
            config_.auto_discovery = !cJSON_IsFalse(Item(saved.get(), "auto_discovery"));
            config_.sound_scheme = ParsePrinterSoundScheme(String(saved.get(), "sound_scheme"))
                                       .value_or(PrinterSoundScheme::Original);
        }
    }
    nvs_close(nvs);
}

bool PrinterMonitor::SaveConfig(const Config& config, std::string& error) {
    Json json(cJSON_CreateObject(), cJSON_Delete);
    if (!json || !cJSON_AddStringToObject(json.get(), "address", config.address.c_str()) ||
        !cJSON_AddStringToObject(json.get(), "api_key", config.api_key.c_str()) ||
        !cJSON_AddStringToObject(json.get(), "identity", config.identity.c_str()) ||
        !cJSON_AddBoolToObject(json.get(), "alerts_enabled", config.alerts_enabled) ||
        !cJSON_AddBoolToObject(json.get(), "auto_discovery", config.auto_discovery) ||
        !cJSON_AddStringToObject(json.get(), "sound_scheme", PrinterSoundSchemeName(config.sound_scheme))) {
        error = "无法生成打印机配置";
        return false;
    }
    const auto encoded = PrintJson(json.get());
    if (encoded.empty()) {
        error = "无法生成打印机配置";
        return false;
    }
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(kNamespace, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_str(nvs, kConfigKey, encoded.c_str());
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "Failed to save printer settings: %s", esp_err_to_name(err));
        error = "打印机配置保存失败";
        return false;
    }
    return true;
}

bool PrinterMonitor::UpdateEndpoint(Config& config, unsigned revision, const std::string& address,
                                    const std::string& identity) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (revision != revision_ || !wifi_connected_) return false;
    Config next = config_;
    bool changed_address = address != next.address;
    bool same_device = !next.identity.empty() && next.identity == identity;
    if (changed_address && !same_device) next.api_key.clear();
    next.address = address;
    if (changed_address || !identity.empty()) next.identity = identity;
    if (changed_address || next.identity != config_.identity) {
        std::string error;
        if (!SaveConfig(next, error)) return false;
        config_ = std::move(next);
    }
    config = config_;
    return true;
}

bool PrinterMonitor::Discover(Config& config, unsigned revision, PrinterState& printer, bool& keep_history) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (revision != revision_ || !wifi_connected_) return false;
        discovery_active_ = true;
    }
    if (!config.address.empty()) {
        printer.Unavailable("正在局域网中搜索原打印机", NowMs());
    }
    // The scanner runs on the monitor task with short, bounded socket waits.
    // Service the offline timer and sound queue between batches.
    auto keep_scanning = [this, revision, &config, &printer]() {
        if (!wifi_connected_) return false;
        if (!config.address.empty()) printer.Tick(NowMs());
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (revision != revision_) return false;
            if (!config.address.empty()) reading_ = printer.Reading();
        }
        ScheduleSound();
        return true;
    };
    std::optional<PrinterDiscovery::Candidate> candidate;
    try {
        candidate = PrinterDiscovery::Find(config.address, config.identity, keep_scanning);
    } catch (...) {
        std::lock_guard<std::mutex> lock(mutex_);
        discovery_active_ = false;
        throw;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        discovery_active_ = false;
    }
    if (!keep_scanning()) return false;
    if (!candidate) {
        if (!config.address.empty()) {
            printer.Unavailable("局域网暂未发现原打印机，保留原地址", NowMs());
        }
        ESP_LOGI(kTag, "No matching Moonraker found; will retry");
        return false;
    }

    // Like the Android recovery flow, check the old endpoint again before
    // replacing it, and confirm the newly discovered identity a second time.
    if (!config.address.empty()) {
        auto old = PrinterDiscovery::CheckAddress(config.address, config.api_key, config.identity);
        if (old.state == PrinterDiscovery::AddressState::Present) {
            keep_history = true;
            return UpdateEndpoint(config, revision, config.address, old.identity);
        }
        if (old.state == PrinterDiscovery::AddressState::AuthRequired) {
            printer.Unavailable("Moonraker 需要 API Key 认证", NowMs());
            return false;
        }
    }
    auto expected = config.identity.empty() ? candidate->identity : config.identity;
    auto confirmed = PrinterDiscovery::CheckAddress(candidate->address, "", expected);
    if (confirmed.state != PrinterDiscovery::AddressState::Present ||
        (!expected.empty() && confirmed.identity != expected) || !keep_scanning()) {
        return false;
    }
    keep_history = candidate->address == config.address ||
                   (!config.identity.empty() && confirmed.identity == config.identity);
    if (!UpdateEndpoint(config, revision, candidate->address, confirmed.identity)) {
        return false;
    }
    ESP_LOGI(kTag, "Automatically selected Moonraker at %s", config.address.c_str());
    return true;
}

bool PrinterMonitor::Configure(const std::optional<std::string>& address, const std::optional<std::string>& api_key,
                               bool alerts_enabled, const std::optional<bool>& auto_discovery, std::string& error,
                               std::optional<PrinterSoundScheme> sound_scheme) {
    std::string normalized;
    if (address && !NormalizeAddress(*address, normalized)) {
        error = "请输入局域网 IP 或主机名，可附加端口，如 192.168.1.20:7125";
        return false;
    }
    if (api_key && !ValidApiKey(*api_key)) {
        error = "API Key 格式无效";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        Config next = config_;
        if (address && next.address != normalized) {
            next.address = std::move(normalized);
            next.identity.clear();
            next.api_key.clear();
        }
        if (api_key) {
            next.api_key = *api_key;
        }
        if (next.address.empty()) next.api_key.clear();
        next.alerts_enabled = alerts_enabled;
        if (auto_discovery) next.auto_discovery = *auto_discovery;
        if (sound_scheme) next.sound_scheme = *sound_scheme;
        bool connection_changed = config_.address != next.address || config_.api_key != next.api_key ||
                                  config_.auto_discovery != next.auto_discovery;
        if (connection_changed || config_.alerts_enabled != next.alerts_enabled ||
            config_.sound_scheme != next.sound_scheme) {
            if (!SaveConfig(next, error)) {
                return false;
            }
            config_ = std::move(next);
            if (connection_changed) {
                ++revision_;
                reading_ = {};
                reading_.detail = "等待连接或搜索打印机";
                discovery_active_ = false;
            }
            if (connection_changed || !config_.alerts_enabled) {
                sounds_.clear();
            }
        }
    }
    if (wifi_connected_) {
        EnsureWorker();
    }
    return true;
}

bool PrinterMonitor::SetAlertsEnabled(bool enabled, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (enabled == config_.alerts_enabled) {
        return true;
    }
    Config next = config_;
    next.alerts_enabled = enabled;
    if (!SaveConfig(next, error)) {
        return false;
    }
    config_ = std::move(next);
    if (!enabled) sounds_.clear();
    return true;
}

bool PrinterMonitor::SetSoundScheme(PrinterSoundScheme scheme, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (scheme == config_.sound_scheme) {
        return true;
    }
    Config next = config_;
    next.sound_scheme = scheme;
    if (!SaveConfig(next, error)) {
        return false;
    }
    config_ = std::move(next);
    return true;
}

PrinterStatusSnapshot PrinterMonitor::GetSnapshot() {
    std::lock_guard<std::mutex> lock(mutex_);
    PrinterStatusSnapshot snapshot{
        .reading = reading_,
        .address = config_.address,
        .wifi_connected = wifi_connected_.load(),
        .auto_discovery = config_.auto_discovery,
        .discovering = discovery_active_,
        .alerts_enabled = config_.alerts_enabled,
        .sound_scheme = config_.sound_scheme,
        .api_key_set = !config_.api_key.empty(),
    };
    if (!snapshot.wifi_connected) {
        snapshot.reading.online = false;
        snapshot.reading.detail = "小智 Wi-Fi 未连接";
    } else if (snapshot.address.empty()) {
        snapshot.reading.online = false;
        if (!snapshot.auto_discovery) {
            snapshot.reading.detail = "打印机监控已停用";
        } else {
            snapshot.reading.detail = snapshot.discovering ? "正在自动搜索局域网打印机" : "暂未发现打印机，将自动重试";
        }
    } else if (snapshot.discovering) {
        snapshot.reading.online = false;
        snapshot.reading.detail = "正在局域网中搜索原打印机";
    }
    return snapshot;
}

bool PrinterMonitor::HasActivePrint() {
    std::lock_guard<std::mutex> lock(mutex_);
    return wifi_connected_.load() && !config_.address.empty() && !discovery_active_ &&
           reading_.online && reading_.IsPrinting();
}

std::string PrinterMonitor::StatusJson(bool include_config) {
    auto snapshot = GetSnapshot();
    Json root(cJSON_CreateObject(), cJSON_Delete);
    cJSON_AddBoolToObject(root.get(), "configured", !snapshot.address.empty());
    cJSON_AddBoolToObject(root.get(), "alerts_enabled", snapshot.alerts_enabled);
    cJSON_AddStringToObject(root.get(), "sound_scheme", PrinterSoundSchemeName(snapshot.sound_scheme));
    cJSON_AddBoolToObject(root.get(), "auto_discovery", snapshot.auto_discovery);
    cJSON_AddBoolToObject(root.get(), "discovering", snapshot.discovering);
    if (include_config) {
        cJSON_AddStringToObject(root.get(), "address", snapshot.address.c_str());
        cJSON_AddBoolToObject(root.get(), "api_key_set", snapshot.api_key_set);
    }
    snapshot.reading.AddToJson(root.get(), NowMs());
    return PrintJson(root.get());
}

void PrinterMonitor::RegisterMcpTools() {
    auto& server = McpServer::GetInstance();
    server.AddTool("self.printer.get_status",
        "只读查询局域网 Klipper/Moonraker 打印机（例如 Snapmaker U1）当前状态、任务文件、打印进度、"
        "已打印时间、粗略剩余时间、层数、热床及各喷头温度、异常或离线原因。"
        "当用户询问打印机、是否打印完成、还要多久、是否暂停或缺料、打印温度时调用本工具。"
        "sound_scheme 为当前小智打印机提示音方案：original（原创）或 bambu（拓竹），询问当前提示音方案时也调用本工具。"
        "online 为 false 时说明当前连接或自动搜索状态，缺少的字段表示当前不可用。"
        "仅支持状态查询，无法暂停、取消、启动打印、调整温度或执行其他打印机操作。",
        PropertyList(), [this](const PropertyList&) -> ReturnValue {
            return StatusJson();
        });
    server.AddTool("self.audio_speaker.set_printer_alerts",
        "开启或关闭小智本机的打印机提示音。此设置只影响小智的喇叭，关闭后继续监控打印机并可语音查询。",
        PropertyList({Property("enabled", kPropertyTypeBoolean)}),
        [this](const PropertyList& properties) -> ReturnValue {
            bool enabled = properties["enabled"].value<bool>();
            std::string error;
            if (!SetAlertsEnabled(enabled, error)) {
                return error;
            }
            return enabled ? "已开启打印机提示音" : "已关闭打印机提示音";
        });
    server.AddTool("self.audio_speaker.set_printer_sound_scheme",
        "切换小智本机的打印机提示音方案，设置会立即保存，重启后仍然生效。"
        "当用户要求切换打印机提示音、音效或语音方案时调用本工具。"
        "scheme 必须是 original（原创提示音，默认）或 bambu（拓竹、原有提示音）。",
        PropertyList({Property("scheme", kPropertyTypeString)}),
        [this](const PropertyList& properties) -> ReturnValue {
            auto scheme = ParsePrinterSoundScheme(properties["scheme"].value<std::string>());
            if (!scheme) {
                return std::string("不支持该提示音方案，请选择 original（原创）或 bambu（拓竹）");
            }
            std::string error;
            if (!SetSoundScheme(*scheme, error)) {
                return error;
            }
            return *scheme == PrinterSoundScheme::Original ? "已切换至原创打印机提示音" : "已切换至拓竹打印机提示音";
        });
}

void PrinterMonitor::SetWifiConnected(bool connected) {
    wifi_connected_ = connected;
    if (connected) {
        bool configured;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            configured = !config_.address.empty() || config_.auto_discovery;
        }
        if (configured) EnsureWorker();
    }
}

void PrinterMonitor::EnsureWorker() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (task_) {
        return;
    }
    if (xTaskCreate([](void* arg) {
            static_cast<PrinterMonitor*>(arg)->Run();
        }, "printer_monitor", 7168, this, 2, &task_) != pdPASS) {
        reading_.detail = "打印机监控任务创建失败，等待重新连接 Wi-Fi";
        task_ = nullptr;
        ESP_LOGE(kTag, "Failed to start printer monitor");
    }
}

void PrinterMonitor::QueueAlert(PrinterAlert alert, unsigned revision) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (revision != revision_ || !config_.alerts_enabled) {
        return;
    }
    if (sounds_.size() >= kMaxPendingSounds) {
        sounds_.pop_front();
    }
    sounds_.push_back(alert);
    ESP_LOGI(kTag, "%s", PrinterAlertName(alert));
}

bool PrinterMonitor::PreviewSound(PrinterAlert alert) {
    EnsureWorker();
    std::lock_guard<std::mutex> lock(mutex_);
    if (!task_ || !config_.alerts_enabled || sounds_.size() >= kMaxPendingSounds) {
        return false;
    }
    sounds_.push_back(alert);
    return true;
}

void PrinterMonitor::ScheduleSound() {
    auto& app = Application::GetInstance();
    auto state = app.GetDeviceState();
    if (state != kDeviceStateIdle && state != kDeviceStateActivating) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (sound_scheduled_ || sounds_.empty()) {
            return;
        }
        sound_scheduled_ = true;
    }
    try {
        app.Schedule([this]() {
            auto& app = Application::GetInstance();
            auto state = app.GetDeviceState();
            std::optional<PrinterAlert> alert;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                sound_scheduled_ = false;
                // Activation may take a long time without the cloud. The audio
                // service is already initialized, and LAN alerts still work.
                if (config_.alerts_enabled && !sounds_.empty() &&
                    (state == kDeviceStateIdle || state == kDeviceStateActivating) &&
                    app.GetAudioService().IsIdle()) {
                    try {
                        if (app.GetAudioService().TryPlaySound(Sound(sounds_.front(), config_.sound_scheme))) {
                            alert = sounds_.front();
                            sounds_.pop_front();
                            ESP_LOGI(kTag, "Playing %s (%s)", PrinterAlertName(*alert),
                                     PrinterSoundSchemeName(config_.sound_scheme));
                        }
                    } catch (const std::bad_alloc&) {
                        ESP_LOGW(kTag, "Not enough memory to queue printer sound");
                    }
                }
            }
            if (alert && state == kDeviceStateIdle) {
                Board::GetInstance().GetDisplay()->ShowNotification(PrinterAlertName(*alert), 3000);
            }
        });
    } catch (const std::bad_alloc&) {
        std::lock_guard<std::mutex> lock(mutex_);
        sound_scheduled_ = false;
    }
}

void PrinterMonitor::Run() {
    MoonrakerSession session;
    unsigned revision = static_cast<unsigned>(-1);
    std::optional<PrinterState> printer;
    int64_t next_connect = 0;
    int64_t retry_ms = 1000;
    int64_t next_discovery = 0;
    Config config;
    while (true) {
        try {
            unsigned config_revision;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                config_revision = revision_;
                if (!printer || revision != config_revision) {
                    config = config_;
                }
            }
            int64_t now = NowMs();
            if (!printer || revision != config_revision) {
                session.Close();
                printer.emplace([this, config_revision](PrinterAlert alert) {
                    QueueAlert(alert, config_revision);
                });
                revision = config_revision;
                retry_ms = 1000;
                next_connect = now;
                next_discovery = now;
                if (!config.address.empty()) {
                    printer->Unavailable("等待连接打印机", now);
                }
            }

            if (!wifi_connected_) {
                if (session.IsOpen()) session.Close();
                if (!config.address.empty()) printer->Unavailable("小智 Wi-Fi 未连接", now);
                next_connect = now;
                next_discovery = now;
            } else if (!session.IsOpen() && now >= next_connect) {
                bool can_connect = false;
                bool auth_required = false;
                if (!config.address.empty()) {
                    auto check = PrinterDiscovery::CheckAddress(config.address, config.api_key, config.identity);
                    switch (check.state) {
                        case PrinterDiscovery::AddressState::Present:
                            can_connect = UpdateEndpoint(config, revision, config.address, check.identity);
                            break;
                        case PrinterDiscovery::AddressState::AuthRequired:
                            auth_required = true;
                            printer->Unavailable("Moonraker 需要 API Key 认证", NowMs());
                            break;
                        case PrinterDiscovery::AddressState::DifferentPrinter:
                            printer->Unavailable("原地址上的设备身份已变化", NowMs());
                            break;
                        case PrinterDiscovery::AddressState::Unreachable:
                            printer->Unavailable("Moonraker 暂时无法访问", NowMs());
                            break;
                    }
                }
                // A reachable Moonraker with Klipper still starting stays
                // at its saved address. Only a genuinely unavailable or
                // mismatched endpoint triggers a subnet scan.
                if (!can_connect && !auth_required && config.auto_discovery &&
                    (config.api_key.empty() || !config.identity.empty()) && NowMs() >= next_discovery) {
                    bool keep_history = false;
                    can_connect = Discover(config, revision, *printer, keep_history);
                    next_discovery = NowMs() + kDiscoveryIntervalMs;
                    if (can_connect && !keep_history) {
                        printer.emplace([this, revision](PrinterAlert alert) { QueueAlert(alert, revision); });
                        printer->Unavailable("正在连接自动发现的打印机", NowMs());
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (revision != revision_) can_connect = false;
                }
                if (!can_connect || !wifi_connected_ ||
                    !session.Open(config.address, config.api_key, NowMs())) {
                    next_connect = NowMs() + retry_ms;
                    retry_ms = std::min<int64_t>(retry_ms * 2, 15000);
                    if (can_connect) printer->Unavailable("无法启动 Moonraker 连接", NowMs());
                }
            }
            if (session.IsOpen() && !session.Poll(*printer, NowMs())) {
                session.Close();
                printer->Unavailable("Moonraker 连接中断，正在重连", NowMs());
                next_connect = NowMs() + retry_ms;
                retry_ms = std::min<int64_t>(retry_ms * 2, 15000);
            }
            if (!config.address.empty()) {
                if (printer->Reading().online) retry_ms = 1000;
                printer->Tick(NowMs());
                std::lock_guard<std::mutex> lock(mutex_);
                if (revision == revision_) {
                    reading_ = printer->Reading();
                }
            }
            ScheduleSound();
        } catch (const std::bad_alloc&) {
            ESP_LOGW(kTag, "Insufficient memory, retrying printer monitor");
            session.Close();
            next_connect = NowMs() + 5000;
            if (printer) {
                printer->Unavailable("", NowMs());
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                reading_.online = false;
                reading_.detail.clear();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}
