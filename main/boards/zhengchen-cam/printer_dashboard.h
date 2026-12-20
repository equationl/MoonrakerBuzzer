#pragma once

#include "printer_state.h"

#include <lvgl.h>

// The standby page uses a single LVGL drawing object and a few labels for
// scrolling text. This keeps the internal RAM used by the dashboard small.
class PrinterDashboard {
public:
    static constexpr int kSystemBarHeight = 28;

    PrinterDashboard(lv_obj_t* screen, int width, int height);
    ~PrinterDashboard();

    lv_obj_t* Root() const { return root_; }
    bool IsVisible() const;
    void SetVisible(bool visible);
    void Update(const PrinterStatusSnapshot& snapshot, int64_t now_ms);

private:
    struct Temperature {
        std::string current = "--";
        std::string target = "--";
        bool operator==(const Temperature&) const = default;
    };

    struct Frame {
        std::string state;
        uint32_t accent = 0;
        int progress = -1;  // Parts per thousand, or -1 if unavailable.
        std::string percent = "--%";
        std::string remaining = "--";
        std::string elapsed = "--";
        std::string layers = "--/--";
        Temperature bed;
        std::array<Temperature, 4> nozzles;
        int active_tool = -1;

        bool operator==(const Frame&) const = default;
    };

    void Draw(lv_layer_t* layer) const;

    int width_;
    int height_;
    bool portrait_;
    lv_obj_t* root_;
    lv_obj_t* filename_label_;
    lv_obj_t* detail_label_;
    lv_obj_t* age_label_;
    Frame frame_;
};
