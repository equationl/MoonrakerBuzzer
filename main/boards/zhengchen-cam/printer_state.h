#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <cJSON.h>

enum class PrinterAlert {
    Started, Paused, Resumed, Completed, Cancelled, Error, Offline, Online,
    FilamentLoaded, FilamentUnloaded
};

const char* PrinterAlertName(PrinterAlert alert);

enum class PrinterSoundScheme { Original, Bambu };

const char* PrinterSoundSchemeName(PrinterSoundScheme scheme);
std::optional<PrinterSoundScheme> ParsePrinterSoundScheme(std::string_view name);

struct PrinterTemperature {
    std::optional<double> current;
    std::optional<double> target;
};

struct PrinterReading {
    bool online = false;
    std::string klipper_state;
    std::string print_state;
    std::string filename;
    std::string detail;
    std::string active_tool;
    std::optional<double> progress;
    std::optional<double> duration;
    std::optional<double> current_layer;
    std::optional<double> total_layers;
    PrinterTemperature bed;
    std::array<PrinterTemperature, 4> nozzles;
    int64_t last_update_ms = -1;

    bool IsPrinting() const;
    std::optional<double> EstimatedRemainingSeconds() const;
    const char* StateLabel() const;
    void AddToJson(cJSON* json, int64_t now_ms) const;
};

struct PrinterStatusSnapshot {
    PrinterReading reading;
    std::string address;
    bool wifi_connected = false;
    bool auto_discovery = true;
    bool discovering = false;
    bool alerts_enabled = true;
    PrinterSoundScheme sound_scheme = PrinterSoundScheme::Original;
    bool api_key_set = false;
};

// Moonraker's subscription messages contain only changed fields. This class
// owns the merged state, the history cursor and event deduplication. It has
// no dependencies on the network, audio service or RTOS.
class PrinterState {
public:
    explicit PrinterState(std::function<void(PrinterAlert)> notify);

    const PrinterReading& Reading() const { return reading_; }
    bool ObserveStatus(const cJSON* status, bool snapshot, int64_t now_ms);
    void Unavailable(const std::string& reason, int64_t now_ms);
    void Tick(int64_t now_ms);

    void ObserveException(const cJSON* exception, int64_t now_ms);
    void ClearException();
    void ObserveHistoryEvent(const cJSON* event, int64_t now_ms);
    bool ObserveHistoryPage(const cJSON* jobs, int64_t now_ms);
    void HistoryUnavailable() { history_available_ = false; }
    bool HasHistoryBaseline() const { return history_initialized_; }
    double HistoryCursor() const { return history_cursor_; }

private:
    struct Job {
        std::string id;
        std::string filename;
        std::string status;
        double started = 0;

        static std::optional<Job> Parse(const cJSON* json);
        bool SameJob(const Job& other) const;
    };
    struct PendingTerminal {
        PrinterAlert alert;
        std::string filename;
        std::optional<Job> job;
        int64_t due_ms;
    };

    void FinishJob(const Job& job, int64_t now_ms, bool live_notification);
    void FinishFromStatus();
    bool MatchesPending(const Job& job) const;
    bool SeenTerminal(const Job& job) const;
    void RememberTerminal(const Job& job);
    void ObserveFilament();

    std::function<void(PrinterAlert)> notify_;
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> objects_{nullptr, cJSON_Delete};
    PrinterReading reading_;
    bool phase_initialized_ = false;
    std::array<std::optional<PrinterAlert>, 4> pending_filament_alerts_;
    int64_t unavailable_since_ms_ = -1;
    bool offline_reported_ = false;

    bool history_initialized_ = false;
    bool history_available_ = false;
    double history_cursor_ = 0;
    std::optional<Job> active_job_;
    std::deque<Job> recent_terminals_;
    std::optional<PendingTerminal> pending_terminal_;
    bool history_finished_current_phase_ = false;
    std::optional<PrinterAlert> fallback_alert_;
    std::string fallback_filename_;

    std::string exception_key_;
    std::string exception_detail_;
    int64_t exception_ms_ = -1;
    int64_t last_exception_sound_ms_ = -1;
};
