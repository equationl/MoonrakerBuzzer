#include "printer_state.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace {

constexpr int64_t kOfflineGraceMs = 30000;
constexpr int64_t kExceptionRepeatMs = 30000;
constexpr int64_t kTerminalFallbackMs = 5000;
constexpr size_t kRecentTerminalLimit = 64;

const cJSON* Item(const cJSON* root, const char* key) {
    return cJSON_GetObjectItemCaseSensitive(root, key);
}

std::string String(const cJSON* root, const char* key) {
    const auto* value = Item(root, key);
    return cJSON_IsString(value) ? value->valuestring : "";
}

std::optional<double> Number(const cJSON* root, const char* key) {
    const auto* value = Item(root, key);
    if (cJSON_IsNumber(value) && std::isfinite(value->valuedouble)) {
        return value->valuedouble;
    }
    return std::nullopt;
}

void AddNumber(cJSON* root, const char* key, std::optional<double> value) {
    if (value) {
        cJSON_AddNumberToObject(root, key, *value);
    }
}

void Merge(cJSON* target, const cJSON* changes) {
    const cJSON* field = nullptr;
    cJSON_ArrayForEach(field, changes) {
        if (!field->string) {
            continue;
        }
        auto* existing = cJSON_GetObjectItemCaseSensitive(target, field->string);
        if (cJSON_IsObject(existing) && cJSON_IsObject(field)) {
            Merge(existing, field);
            continue;
        }
        auto* copy = cJSON_Duplicate(field, true);
        if (!copy) {
            continue;
        }
        if (existing) {
            cJSON_ReplaceItemInObjectCaseSensitive(target, field->string, copy);
        } else {
            cJSON_AddItemToObject(target, field->string, copy);
        }
    }
}

std::string ExceptionCode(const cJSON* exception) {
    auto level = Number(exception, "level");
    auto id = Number(exception, "id");
    auto index = Number(exception, "index");
    auto code = Number(exception, "code");
    if (!level || !id || !index || !code) {
        return {};
    }
    char text[32];
    snprintf(text, sizeof(text), "%04d-%04d-%04d-%04d",
             static_cast<int>(*level), static_cast<int>(*id),
             static_cast<int>(*index), static_cast<int>(*code));
    return text;
}

std::string ExceptionDetail(const cJSON* exception) {
    std::string code = ExceptionCode(exception);
    std::string message = String(exception, "message");
    if (code.empty()) {
        return message;
    }
    return message.empty() ? code : code + " " + message;
}

std::optional<PrinterAlert> TerminalAlert(const std::string& status) {
    if (status == "completed" || status == "complete") {
        return PrinterAlert::Completed;
    }
    if (status == "cancelled") {
        return PrinterAlert::Cancelled;
    }
    if (status == "error" || status == "klippy_shutdown" ||
        status == "klippy_disconnect" || status == "interrupted" ||
        status == "server_exit") {
        return PrinterAlert::Error;
    }
    return std::nullopt;
}

PrinterTemperature ReadTemperature(const cJSON* objects, const char* name) {
    const auto* heater = Item(objects, name);
    return {Number(heater, "temperature"), Number(heater, "target")};
}

}  // namespace

const char* PrinterAlertName(PrinterAlert alert) {
    switch (alert) {
        case PrinterAlert::Started: return "开始打印";
        case PrinterAlert::Paused: return "打印暂停";
        case PrinterAlert::Resumed: return "打印恢复";
        case PrinterAlert::Completed: return "打印完成";
        case PrinterAlert::Cancelled: return "打印取消";
        case PrinterAlert::Error: return "打印机异常";
        case PrinterAlert::Offline: return "打印机离线";
        case PrinterAlert::Online: return "打印机已重新上线";
        case PrinterAlert::FilamentLoaded: return "进料完成";
        case PrinterAlert::FilamentUnloaded: return "退料完成";
    }
    return "";
}

const char* PrinterSoundSchemeName(PrinterSoundScheme scheme) {
    return scheme == PrinterSoundScheme::Bambu ? "bambu" : "original";
}

std::optional<PrinterSoundScheme> ParsePrinterSoundScheme(std::string_view name) {
    if (name == "original") return PrinterSoundScheme::Original;
    if (name == "bambu") return PrinterSoundScheme::Bambu;
    return std::nullopt;
}

bool PrinterReading::IsPrinting() const {
    return print_state == "printing" || print_state == "paused";
}

std::optional<double> PrinterReading::EstimatedRemainingSeconds() const {
    if (!online || !IsPrinting() || !duration || !progress ||
        *duration < 60 || *progress < 0.05 || *progress > 1) {
        return std::nullopt;
    }
    const double remaining = std::round(*duration * (1 - *progress) / *progress);
    return std::isfinite(remaining) ? std::optional<double>(remaining) : std::nullopt;
}

const char* PrinterReading::StateLabel() const {
    if (!online) {
        return "打印机未就绪";
    }
    if (print_state == "printing") return "打印中";
    if (print_state == "paused") return "已暂停";
    if (print_state == "complete" || print_state == "completed") return "打印完成";
    if (print_state == "cancelled") return "已取消";
    if (print_state == "error") return "打印失败";
    if (print_state == "standby") return "空闲";
    return "未知打印状态";
}

void PrinterReading::AddToJson(cJSON* json, int64_t now_ms) const {
    cJSON_AddBoolToObject(json, "online", online);
    cJSON_AddStringToObject(json, "state", StateLabel());
    cJSON_AddStringToObject(json, "klipper_state", klipper_state.c_str());
    if (!detail.empty()) {
        cJSON_AddStringToObject(json, "message", detail.c_str());
    }
    if (last_update_ms >= 0) {
        cJSON_AddNumberToObject(json, "last_update_seconds_ago",
                                std::max<int64_t>(0, now_ms - last_update_ms) / 1000.0);
    }
    if (!online) {
        return;
    }
    cJSON_AddStringToObject(json, "print_state", print_state.c_str());
    if (!filename.empty()) {
        cJSON_AddStringToObject(json, "filename", filename.c_str());
    }
    if (IsPrinting()) {
        if (progress) {
            cJSON_AddNumberToObject(json, "progress_percent", std::round(*progress * 1000) / 10);
        }
        AddNumber(json, "elapsed_seconds", duration);
        AddNumber(json, "current_layer", current_layer);
        AddNumber(json, "total_layers", total_layers);
        if (auto remaining = EstimatedRemainingSeconds()) {
            cJSON_AddNumberToObject(json, "estimated_remaining_seconds", *remaining);
            cJSON_AddStringToObject(json, "estimate_method", "根据已打印时间和进度粗略估算");
        }
    }
    if (!active_tool.empty()) {
        cJSON_AddStringToObject(json, "active_extruder", active_tool.c_str());
    }
    auto* temperatures = cJSON_AddObjectToObject(json, "temperatures");
    auto add_heater = [temperatures](const char* name, const PrinterTemperature& temperature) {
        if (temperature.current || temperature.target) {
            auto* heater = cJSON_AddObjectToObject(temperatures, name);
            AddNumber(heater, "current_c", temperature.current);
            AddNumber(heater, "target_c", temperature.target);
        }
    };
    add_heater("heater_bed", bed);
    const char* names[] = {"extruder", "extruder1", "extruder2", "extruder3"};
    for (size_t i = 0; i < nozzles.size(); ++i) {
        add_heater(names[i], nozzles[i]);
    }
}

PrinterState::PrinterState(std::function<void(PrinterAlert)> notify)
    : notify_(std::move(notify)) {}

bool PrinterState::ObserveStatus(const cJSON* status, bool snapshot, int64_t now_ms) {
    if (!cJSON_IsObject(status)) {
        return false;
    }
    if (snapshot || !objects_) {
        auto* copy = cJSON_Duplicate(status, true);
        if (!copy) {
            return false;
        }
        objects_.reset(copy);
    } else {
        Merge(objects_.get(), status);
    }

    const auto* stats = Item(objects_.get(), "print_stats");
    const auto* hooks = Item(objects_.get(), "webhooks");
    std::string klipper_state = String(hooks, "state");
    std::string state = String(stats, "state");
    if (klipper_state != "ready" || state.empty()) {
        auto message = String(hooks, "state_message");
        Unavailable(message.empty() ? "Klipper 尚未就绪" : message, now_ms);
        reading_.klipper_state = std::move(klipper_state);
        return false;
    }

    PrinterReading previous = reading_;
    PrinterReading next;
    next.online = true;
    next.klipper_state = std::move(klipper_state);
    next.print_state = std::move(state);
    next.filename = String(stats, "filename");
    next.last_update_ms = now_ms;
    next.detail = String(stats, "message");
    const auto* exception = Item(stats, "exception");
    if (next.detail.empty()) {
        next.detail = ExceptionDetail(exception);
    }
    next.progress = Number(Item(objects_.get(), "virtual_sdcard"), "progress");
    if (next.progress && *next.progress < 0) {
        next.progress.reset();
    } else if (next.progress) {
        next.progress = std::min(*next.progress, 1.0);
    }
    next.duration = Number(stats, "print_duration");
    auto* layers = Item(stats, "info");
    next.current_layer = Number(layers, "current_layer");
    next.total_layers = Number(layers, "total_layer");
    next.active_tool = String(Item(objects_.get(), "toolhead"), "extruder");
    next.bed = ReadTemperature(objects_.get(), "heater_bed");
    const char* extruders[] = {"extruder", "extruder1", "extruder2", "extruder3"};
    for (size_t i = 0; i < next.nozzles.size(); ++i) {
        next.nozzles[i] = ReadTemperature(objects_.get(), extruders[i]);
    }

    bool new_job = next.IsPrinting() &&
                   (!previous.IsPrinting() || previous.filename != next.filename);
    const bool resumed = previous.print_state == "paused" && next.print_state == "printing";
    const auto* incoming_exception = Item(Item(status, "print_stats"), "exception");
    if (new_job) {
        if (pending_terminal_) {
            FinishFromStatus();
        }
        history_finished_current_phase_ = false;
    }
    if (new_job || resumed) {
        ClearException();
        if (!incoming_exception) {
            if (next.detail == ExceptionDetail(exception)) next.detail.clear();
            cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(objects_.get(), "print_stats"),
                                                   "exception");
            exception = nullptr;
        }
    }
    reading_ = std::move(next);
    if (phase_initialized_) {
        if (reading_.print_state == "printing") {
            if (new_job) {
                notify_(PrinterAlert::Started);
            } else if (previous.print_state == "paused") {
                notify_(PrinterAlert::Resumed);
            }
        } else if (reading_.print_state == "paused" &&
                   (previous.print_state != "paused" || new_job)) {
            notify_(PrinterAlert::Paused);
        } else if (previous.IsPrinting() && !reading_.IsPrinting() && !history_finished_current_phase_) {
            if (auto terminal = TerminalAlert(reading_.print_state)) {
                std::optional<Job> job;
                if (active_job_ && active_job_->filename == previous.filename) {
                    job = active_job_;
                }
                pending_terminal_ = PendingTerminal{*terminal, previous.filename, std::move(job),
                                                    now_ms + kTerminalFallbackMs};
                if (!history_available_) {
                    FinishFromStatus();
                }
            }
        }
    } else if (reading_.IsPrinting()) {
        history_finished_current_phase_ = false;
    }

    // Progress/temperature updates merge the old exception into the reading.
    // Only a changed exception produces an alarm, even if it remains active
    // for several minutes.
    const auto detail = ExceptionDetail(exception);
    if (!detail.empty() && (snapshot || incoming_exception)) {
        auto key = ExceptionCode(exception);
        if (key.empty()) key = detail;
        if (phase_initialized_ && key != exception_key_) {
            ObserveException(exception, now_ms);
        } else {
            exception_key_ = std::move(key);
            exception_detail_ = detail;
            if (!phase_initialized_) exception_ms_ = now_ms;
        }
    } else if (incoming_exception && detail.empty()) {
        ClearException();
    }
    if (reading_.detail.empty() && !exception_detail_.empty()) {
        reading_.detail = exception_detail_;
    }

    ObserveFilament();
    phase_initialized_ = true;
    unavailable_since_ms_ = -1;
    if (offline_reported_) {
        offline_reported_ = false;
        notify_(PrinterAlert::Online);
    }
    return true;
}

void PrinterState::ObserveFilament() {
    const char* extruders[] = {"extruder0", "extruder1", "extruder2", "extruder3"};
    for (size_t i = 0; i < pending_filament_alerts_.size(); ++i) {
        const auto* module = Item(objects_.get(), i < 2 ? "filament_feed left" : "filament_feed right");
        const auto* channel = Item(module, extruders[i]);
        // The U1 retains the last commanded action even after the filament is
        // pulled out or the feeder returns to its preloading state.
        auto state = String(channel, "channel_action_state");
        if (state.empty()) {
            state = String(channel, "channel_state");
        }

        std::optional<PrinterAlert> completed;
        if (state == "load_finish" || state == "manual_sta_finish") {
            completed = PrinterAlert::FilamentLoaded;
        } else if (state == "unload_finish") {
            completed = PrinterAlert::FilamentUnloaded;
        }
        auto& pending = pending_filament_alerts_[i];
        if (phase_initialized_ && completed && pending == completed && String(channel, "channel_error") == "ok") {
            notify_(*completed);
        }

        pending.reset();
        if (!completed && state.find("_fail") == std::string::npos) {
            if (state.rfind("load_", 0) == 0 || state.rfind("manual_sta_", 0) == 0) {
                pending = PrinterAlert::FilamentLoaded;
            } else if (state.rfind("unload_", 0) == 0) {
                pending = PrinterAlert::FilamentUnloaded;
            }
        }
    }
}

void PrinterState::Unavailable(const std::string& reason, int64_t now_ms) {
    reading_.online = false;
    reading_.klipper_state.clear();
    reading_.detail = reason;
    phase_initialized_ = false;
    if (unavailable_since_ms_ < 0) {
        unavailable_since_ms_ = now_ms;
    }
}

void PrinterState::Tick(int64_t now_ms) {
    if (pending_terminal_ && (!history_available_ || now_ms >= pending_terminal_->due_ms)) {
        FinishFromStatus();
    }
    if (unavailable_since_ms_ >= 0 && !offline_reported_ &&
        now_ms - unavailable_since_ms_ >= kOfflineGraceMs) {
        offline_reported_ = true;
        notify_(PrinterAlert::Offline);
    }
}

void PrinterState::ObserveException(const cJSON* exception, int64_t now_ms) {
    std::string detail = ExceptionDetail(exception);
    if (detail.empty()) {
        return;
    }
    std::string key = ExceptionCode(exception);
    if (key.empty()) key = detail;
    if (key != exception_key_ || now_ms - exception_ms_ >= kExceptionRepeatMs) {
        exception_key_ = std::move(key);
        exception_ms_ = now_ms;
        if (reading_.online) {
            notify_(PrinterAlert::Error);
            last_exception_sound_ms_ = now_ms;
        }
    }
    exception_detail_ = std::move(detail);
    if (reading_.online) {
        reading_.detail = exception_detail_;
    }
}

void PrinterState::ClearException() {
    if (reading_.detail == exception_detail_) {
        reading_.detail.clear();
    }
    exception_key_.clear();
    exception_detail_.clear();
    exception_ms_ = -1;
}

std::optional<PrinterState::Job> PrinterState::Job::Parse(const cJSON* json) {
    Job job{String(json, "job_id"), String(json, "filename"), String(json, "status"),
            Number(json, "start_time").value_or(0)};
    if (job.id.empty() || job.started <= 0 || job.status.empty()) {
        return std::nullopt;
    }
    return job;
}

bool PrinterState::Job::SameJob(const Job& other) const {
    return id == other.id && started == other.started;
}

bool PrinterState::SeenTerminal(const Job& job) const {
    return std::any_of(recent_terminals_.begin(), recent_terminals_.end(),
                       [&job](const Job& previous) { return job.SameJob(previous); });
}

void PrinterState::RememberTerminal(const Job& job) {
    recent_terminals_.push_back(job);
    if (recent_terminals_.size() > kRecentTerminalLimit) {
        recent_terminals_.pop_front();
    }
}

bool PrinterState::MatchesPending(const Job& job) const {
    if (!pending_terminal_) return false;
    return pending_terminal_->job ? pending_terminal_->job->SameJob(job)
                                  : pending_terminal_->filename == job.filename;
}

void PrinterState::FinishJob(const Job& job, int64_t now_ms, bool live_notification) {
    if (job.started <= history_cursor_ || SeenTerminal(job)) {
        return;
    }
    RememberTerminal(job);
    const bool active = active_job_ && active_job_->SameJob(job);
    const bool pending = MatchesPending(job);
    if (pending) {
        pending_terminal_.reset();
    }
    if (pending || ((active || live_notification) && reading_.IsPrinting() &&
                    reading_.filename == job.filename)) {
        history_finished_current_phase_ = true;
    }
    if (active) {
        active_job_.reset();
    }
    if (auto alert = TerminalAlert(job.status)) {
        if (fallback_alert_ == alert && fallback_filename_ == job.filename) {
            fallback_alert_.reset();
            fallback_filename_.clear();
        } else if (*alert != PrinterAlert::Error || (!active && !pending) ||
                   last_exception_sound_ms_ < 0 || now_ms - last_exception_sound_ms_ >= 2000) {
            notify_(*alert);
        }
    }
}

void PrinterState::FinishFromStatus() {
    auto terminal = std::move(*pending_terminal_);
    pending_terminal_.reset();
    if (terminal.job) {
        if (SeenTerminal(*terminal.job)) {
            return;
        }
        RememberTerminal(*terminal.job);
        if (active_job_ && active_job_->SameJob(*terminal.job)) {
            active_job_.reset();
        }
    } else {
        fallback_alert_ = terminal.alert;
        fallback_filename_ = terminal.filename;
    }
    notify_(terminal.alert);
}

void PrinterState::ObserveHistoryEvent(const cJSON* event, int64_t now_ms) {
    auto job = Job::Parse(Item(event, "job"));
    if (!job) {
        return;
    }
    auto action = String(event, "action");
    if (action == "added" && job->status == "in_progress" &&
        job->started > history_cursor_ && !SeenTerminal(*job)) {
        history_available_ = true;
        active_job_ = std::move(job);
    } else if (action == "finished") {
        history_available_ = true;
        FinishJob(*job, now_ms, true);
    }
}

bool PrinterState::ObserveHistoryPage(const cJSON* jobs, int64_t now_ms) {
    if (!cJSON_IsArray(jobs)) {
        HistoryUnavailable();
        return false;
    }
    history_available_ = true;
    const bool baseline = !history_initialized_;
    const double old_cursor = history_cursor_;
    double newest = old_cursor;
    const cJSON* entry = nullptr;
    cJSON_ArrayForEach(entry, jobs) {
        auto job = Job::Parse(entry);
        if (!job) {
            continue;
        }
        if (job->status == "in_progress") {
            if (!active_job_ || active_job_->started <= job->started) {
                active_job_ = std::move(job);
            }
            continue;
        }
        if (!baseline || MatchesPending(*job)) {
            FinishJob(*job, now_ms, false);
        }
        newest = std::max(newest, job->started);
    }
    history_cursor_ = newest;
    history_initialized_ = true;
    if (baseline) {
        fallback_alert_.reset();
        fallback_filename_.clear();
    }
    return !baseline && newest > old_cursor;
}
