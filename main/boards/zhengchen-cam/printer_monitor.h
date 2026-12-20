#pragma once

#include "printer_state.h"

#include <atomic>
#include <mutex>
#include <optional>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

class PrinterMonitor {
public:
    static PrinterMonitor& GetInstance();

    void RegisterMcpTools();
    void SetWifiConnected(bool connected);
    PrinterStatusSnapshot GetSnapshot();
    bool HasActivePrint();
    std::string StatusJson(bool include_config = false);

    // An omitted key keeps the saved key for the same address. Changing the
    // address without specifying a key clears it.
    bool Configure(const std::optional<std::string>& address, const std::optional<std::string>& api_key,
                   bool alerts_enabled, const std::optional<bool>& auto_discovery, std::string& error);
    bool SetAlertsEnabled(bool enabled, std::string& error);
    bool PreviewSound(PrinterAlert alert);

private:
    struct Config {
        std::string address;
        std::string api_key;
        std::string identity;
        bool alerts_enabled = true;
        bool auto_discovery = true;
    };

    PrinterMonitor();
    void EnsureWorker();
    void Run();
    bool SaveConfig(const Config& config, std::string& error);
    bool UpdateEndpoint(Config& config, unsigned revision, const std::string& address,
                        const std::string& identity);
    bool Discover(Config& config, unsigned revision, PrinterState& printer, bool& keep_history);
    void QueueAlert(PrinterAlert alert, unsigned revision);
    void ScheduleSound();

    std::mutex mutex_;
    Config config_;
    unsigned revision_ = 0;
    PrinterReading reading_;
    std::deque<PrinterAlert> sounds_;
    bool sound_scheduled_ = false;
    bool discovery_active_ = false;
    std::atomic<bool> wifi_connected_{false};
    TaskHandle_t task_ = nullptr;
};
