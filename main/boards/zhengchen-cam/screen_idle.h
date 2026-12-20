#pragma once

#include <atomic>
#include <cstdint>

#include <esp_log.h>
#include <esp_timer.h>

#include "backlight.h"
#include "device_state.h"

// Only the backlight is switched off. The application, audio service and
// printer monitor keep running normally.
class ScreenIdle {
public:
    static constexpr uint32_t kTimeoutSeconds = 5 * 60;

    static ScreenIdle& GetInstance() {
        static ScreenIdle instance;
        return instance;
    }

    void Activity() {
        last_activity_seconds_.store(NowSeconds());
    }

    // Called on the application thread at state transitions and clock ticks.
    void Update(DeviceState state, bool print_active, Backlight* backlight) {
        const bool keep_awake = state != kDeviceStateIdle || print_active;
        // Start a fresh idle timeout when an active print ends or disconnects,
        // even if the application missed clock ticks during the print.
        if (keep_awake || print_was_active_) {
            Activity();
        }
        print_was_active_ = print_active;
        const auto last_activity = last_activity_seconds_.load();
        const bool should_turn_off = !keep_awake &&
            NowSeconds() - last_activity >= kTimeoutSeconds;
        if (!backlight || should_turn_off == off_.load()) {
            return;
        }

        if (should_turn_off) {
            backlight->SetBrightness(0);
            ESP_LOGI("ScreenIdle", "Backlight off after 5 minutes of idle time");
        } else {
            backlight->RestoreBrightness();
            ESP_LOGI("ScreenIdle", "Backlight restored");
        }
        off_.store(should_turn_off);
    }

    bool IsOff() const { return off_.load(); }

private:
    static uint32_t NowSeconds() {
        return static_cast<uint32_t>(esp_timer_get_time() / 1000000);
    }

    std::atomic<uint32_t> last_activity_seconds_{0};
    std::atomic<bool> off_{false};
    bool print_was_active_ = false;
};
