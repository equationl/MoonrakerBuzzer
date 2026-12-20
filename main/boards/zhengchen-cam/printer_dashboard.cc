#include "printer_dashboard.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <utility>

LV_FONT_DECLARE(font_puhui_14_1);
LV_FONT_DECLARE(font_puhui_basic_20_4);
LV_FONT_DECLARE(font_puhui_basic_30_4);

namespace {

constexpr uint32_t kBackground = 0x000000;
constexpr uint32_t kSurface = 0x0A1417;
constexpr uint32_t kBorder = 0x294144;
constexpr uint32_t kText = 0xE4F1EE;
constexpr uint32_t kMuted = 0x8BA5A6;
constexpr uint32_t kGreen = 0x63FFBD;
constexpr uint32_t kCyan = 0x52DAE8;
constexpr uint32_t kAmber = 0xFFCA70;
constexpr uint32_t kRed = 0xFF6878;
constexpr int kMargin = 10;
constexpr int kGap = 4;

struct StatusStyle {
    const char* text;
    uint32_t color;
};

StatusStyle DescribeStatus(const PrinterStatusSnapshot& snapshot) {
    const auto& reading = snapshot.reading;
    if (!snapshot.wifi_connected) return {"NO WI-FI", kAmber};
    if (snapshot.discovering) return {"SEARCHING", kCyan};
    if (snapshot.address.empty()) {
        return snapshot.auto_discovery ? StatusStyle{"NO PRINTER", kAmber} : StatusStyle{"DISABLED", kMuted};
    }
    if (!reading.online) {
        if (reading.klipper_state == "startup") return {"STARTING", kAmber};
        if (reading.klipper_state == "shutdown" || reading.klipper_state == "error") {
            return {"KLIPPER ERR", kRed};
        }
        return {"OFFLINE", kRed};
    }
    if (reading.print_state == "printing") return {"PRINTING", kGreen};
    if (reading.print_state == "paused") return {"PAUSED", kAmber};
    if (reading.print_state == "complete" || reading.print_state == "completed") return {"COMPLETE", kGreen};
    if (reading.print_state == "cancelled") return {"CANCELLED", kAmber};
    if (reading.print_state == "error") return {"FAILED", kRed};
    if (reading.print_state == "standby") return {"STANDBY", kCyan};
    return {"UNKNOWN", kAmber};
}

std::string FormatDuration(std::optional<double> seconds, bool estimate = false) {
    if (!seconds || !std::isfinite(*seconds) || *seconds < 0) return "--";
    if (*seconds >= 100 * 3600) return estimate ? "~99h+" : "99h+";
    if (estimate && *seconds > 0 && *seconds < 60) return "<1m";
    const auto minutes = static_cast<unsigned>(*seconds / 60);
    char text[20];
    const char* prefix = estimate ? "~" : "";
    if (minutes >= 60) {
        snprintf(text, sizeof(text), "%s%uh%02um", prefix, minutes / 60, minutes % 60);
    } else {
        snprintf(text, sizeof(text), "%s%um", prefix, minutes);
    }
    return text;
}

std::string FormatNumber(std::optional<double> value, double minimum, double maximum) {
    if (!value || !std::isfinite(*value) || *value < minimum || *value > maximum) return "--";
    return std::to_string(std::lround(*value));
}

std::string FormatAge(int64_t last_update_ms, int64_t now_ms) {
    if (last_update_ms < 0) return "RX --";
    const int64_t seconds = std::max<int64_t>(0, now_ms - last_update_ms) / 1000;
    if (seconds < 60) return "RX " + std::to_string(seconds) + "s";
    if (seconds < 3600) return "RX " + std::to_string(seconds / 60) + "m";
    if (seconds < 100 * 3600) return "RX " + std::to_string(seconds / 3600) + "h";
    return "RX 99h+";
}

// Filenames and printer messages can be long and contain newlines. Keep the
// scrolling text bounded and avoid splitting a UTF-8 character.
std::string SingleLine(std::string_view input) {
    size_t length = std::min<size_t>(input.size(), 256);
    while (length < input.size() && length > 0 && (static_cast<unsigned char>(input[length]) & 0xC0) == 0x80) {
        --length;
    }
    std::string text(input.substr(0, length));
    for (char& ch : text) {
        if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
    }
    if (length < input.size()) text += "...";
    return text;
}

lv_obj_t* CreateLabel(lv_obj_t* parent, int x, int y, int width, const lv_font_t* font,
                      uint32_t color, lv_label_long_mode_t mode) {
    auto* label = lv_label_create(parent);
    lv_obj_remove_style_all(label);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_size(label, width, font->line_height);
    lv_label_set_long_mode(label, mode);
    lv_label_set_text(label, "");
    return label;
}

void SetText(lv_obj_t* label, const std::string& text) {
    if (text != lv_label_get_text(label)) lv_label_set_text(label, text.c_str());
}

void SetTextColor(lv_obj_t* label, uint32_t color) {
    const auto value = lv_color_hex(color);
    if (!lv_color_eq(lv_obj_get_style_text_color(label, LV_PART_MAIN), value)) {
        lv_obj_set_style_text_color(label, value, 0);
    }
}

// Coordinates are relative to the dashboard. Skip draw tasks outside the
// current LCD flush stripe so the renderer needs very little working memory.
struct Painter {
    lv_layer_t* layer;
    lv_area_t origin;

    lv_area_t Area(int x, int y, int w, int h) const {
        return {origin.x1 + x, origin.y1 + y, origin.x1 + x + w - 1, origin.y1 + y + h - 1};
    }

    bool Intersects(const lv_area_t& area) const {
        const auto& clip = layer->_clip_area;
        return area.x1 <= area.x2 && area.y1 <= area.y2 &&
               area.x1 <= clip.x2 && area.x2 >= clip.x1 && area.y1 <= clip.y2 && area.y2 >= clip.y1;
    }

    void Fill(int x, int y, int w, int h, uint32_t color) const {
        const auto area = Area(x, y, w, h);
        if (!Intersects(area)) return;
        lv_draw_fill_dsc_t dsc;
        lv_draw_fill_dsc_init(&dsc);
        dsc.color = lv_color_hex(color);
        lv_draw_fill(layer, &dsc, &area);
    }

    void Box(int x, int y, int w, int h, uint32_t color, uint32_t border) const {
        Fill(x, y, w, h, border);
        Fill(x + 1, y + 1, w - 2, h - 2, color);
    }

    void Text(int x, int y, int width, const lv_font_t* font, const char* text, uint32_t color,
              lv_text_align_t align = LV_TEXT_ALIGN_LEFT, int letter_space = 0) const {
        const auto area = Area(x, y, width, font->line_height);
        if (!Intersects(area)) return;
        lv_draw_label_dsc_t dsc;
        lv_draw_label_dsc_init(&dsc);
        dsc.font = font;
        dsc.text = text;
        dsc.text_local = 1;
        dsc.color = lv_color_hex(color);
        dsc.align = align;
        dsc.letter_space = letter_space;
        lv_draw_label(layer, &dsc, &area);
    }
};

}  // namespace

PrinterDashboard::PrinterDashboard(lv_obj_t* screen, int width, int height)
    : width_(width), height_(height - kSystemBarHeight), portrait_(height > width) {
    root_ = lv_obj_create(screen);
    lv_obj_remove_style_all(root_);
    lv_obj_set_size(root_, width_, height_);
    lv_obj_set_pos(root_, 0, kSystemBarHeight);
    lv_obj_set_style_bg_color(root_, lv_color_hex(kBackground), 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    lv_obj_add_event_cb(root_, [](lv_event_t* event) {
        auto* dashboard = static_cast<PrinterDashboard*>(lv_event_get_user_data(event));
        dashboard->Draw(lv_event_get_layer(event));
    }, LV_EVENT_DRAW_MAIN, this);

    filename_label_ = CreateLabel(root_, kMargin, 24, width_ - 2 * kMargin,
                                  &font_puhui_14_1, kText, LV_LABEL_LONG_SCROLL_CIRCULAR);
    const int age_width = 76;
    const int footer_y = height_ - 19;
    detail_label_ = CreateLabel(root_, kMargin, footer_y, width_ - 2 * kMargin - age_width - kGap,
                                &font_puhui_14_1, kMuted, LV_LABEL_LONG_SCROLL_CIRCULAR);
    age_label_ = CreateLabel(root_, width_ - kMargin - age_width, footer_y + 1, age_width,
                             &lv_font_montserrat_14, kMuted, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(age_label_, LV_TEXT_ALIGN_RIGHT, 0);
}

PrinterDashboard::~PrinterDashboard() {
    lv_obj_delete(root_);
}

bool PrinterDashboard::IsVisible() const {
    return !lv_obj_has_flag(root_, LV_OBJ_FLAG_HIDDEN);
}

void PrinterDashboard::SetVisible(bool visible) {
    if (visible == IsVisible()) return;
    if (visible) {
        lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
}

void PrinterDashboard::Update(const PrinterStatusSnapshot& snapshot, int64_t now_ms) {
    const auto& reading = snapshot.reading;
    const auto status = DescribeStatus(snapshot);
    const bool online = reading.online;
    const bool completed = online && (reading.print_state == "complete" || reading.print_state == "completed");
    const bool running = online && reading.IsPrinting();
    const bool has_job = running || completed ||
                         (online && (reading.print_state == "cancelled" || reading.print_state == "error"));

    Frame next;
    next.state = status.text;
    next.accent = status.color;
    if (completed) {
        next.progress = 1000;
        next.remaining = "0m";
    } else if (running) {
        if (reading.progress && std::isfinite(*reading.progress) && *reading.progress >= 0) {
            next.progress = std::lround(std::clamp(*reading.progress, 0.0, 1.0) * 1000);
        }
        next.remaining = FormatDuration(reading.EstimatedRemainingSeconds(), true);
    }
    if (next.progress == 1000) {
        next.percent = "100%";
    } else if (next.progress >= 0) {
        next.percent = std::to_string(next.progress / 10) + "." + std::to_string(next.progress % 10) + "%";
    }
    if (has_job) {
        next.elapsed = FormatDuration(reading.duration);
        next.layers = FormatNumber(reading.current_layer, 0, 99999) + "/" +
                      FormatNumber(reading.total_layers, 1, 99999);
    }

    if (online) {
        auto temperature = [](const PrinterTemperature& heater) -> Temperature {
            return {FormatNumber(heater.current, -99, 999), FormatNumber(heater.target, -99, 999)};
        };
        next.bed = temperature(reading.bed);
        const char* tools[] = {"extruder", "extruder1", "extruder2", "extruder3"};
        for (size_t i = 0; i < next.nozzles.size(); ++i) {
            next.nozzles[i] = temperature(reading.nozzles[i]);
            if (reading.active_tool == tools[i]) next.active_tool = static_cast<int>(i);
        }
    }

    if (next != frame_) {
        frame_ = std::move(next);
        lv_obj_invalidate(root_);
    }

    std::string_view filename = "No active job";
    if (!online) {
        filename = snapshot.address.empty() ? std::string_view("Waiting for Moonraker") : std::string_view(snapshot.address);
    } else if (has_job) {
        if (reading.filename.empty()) {
            filename = "Unknown file";
        } else {
            const auto slash = reading.filename.find_last_of('/');
            filename = std::string_view(reading.filename).substr(slash == std::string::npos ? 0 : slash + 1);
        }
    }
    SetText(filename_label_, SingleLine(filename));
    SetTextColor(filename_label_, has_job ? kText : kMuted);

    if (!reading.detail.empty()) {
        SetText(detail_label_, SingleLine(reading.detail));
        SetTextColor(detail_label_, online ? kAmber : status.color);
    } else {
        SetText(detail_label_, online ? SingleLine(snapshot.address) : "Waiting for status");
        SetTextColor(detail_label_, kMuted);
    }
    SetText(age_label_, FormatAge(reading.last_update_ms, now_ms));
}

void PrinterDashboard::Draw(lv_layer_t* layer) const {
    lv_area_t origin;
    lv_obj_get_coords(root_, &origin);
    const Painter p{layer, origin};
    const auto* small = &lv_font_montserrat_14;
    const auto* medium = &font_puhui_basic_20_4;
    const auto* large = &font_puhui_basic_30_4;
    const int content_width = width_ - 2 * kMargin;
    const int right = width_ - kMargin;

    p.Fill(0, 0, width_, 1, kBorder);
    p.Text(kMargin, 5, 100, small, "PRINTER", kText, LV_TEXT_ALIGN_LEFT, 1);
    lv_point_t state_size;
    lv_text_get_size(&state_size, frame_.state.c_str(), small, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    p.Fill(right - state_size.x - 12, 10, 6, 6, frame_.accent);
    p.Text(right - state_size.x, 5, state_size.x, small, frame_.state.c_str(), frame_.accent);

    const int progress_y = 42;
    const int bar_y = 82;
    const int half = content_width / 2;
    p.Text(kMargin, progress_y, half + 4, large, frame_.percent.c_str(),
           frame_.progress < 0 ? kMuted : frame_.accent);
    p.Text(kMargin + half, progress_y, half, small, "REMAIN", kMuted, LV_TEXT_ALIGN_RIGHT);
    p.Text(kMargin + half, progress_y + 15, half, medium, frame_.remaining.c_str(), kText, LV_TEXT_ALIGN_RIGHT);

    p.Fill(kMargin, bar_y, content_width, 8, kBorder);
    if (frame_.progress > 0) {
        p.Fill(kMargin, bar_y, content_width * frame_.progress / 1000, 8, frame_.accent);
    }
    for (int i = 1; i < 10; ++i) {
        p.Fill(kMargin + content_width * i / 10, bar_y, 2, 8, kBackground);
    }

    if (portrait_) {
        p.Text(kMargin, 95, half, small, "LAYER", kMuted);
        p.Text(kMargin + half, 95, half, small, "ELAPSED", kMuted, LV_TEXT_ALIGN_RIGHT);
        const auto* layer_font = frame_.layers.size() > 9 ? small : medium;
        p.Text(kMargin, 110 + (medium->line_height - layer_font->line_height) / 2,
               half, layer_font, frame_.layers.c_str(), kText);
        p.Text(kMargin + half, 110, half, medium, frame_.elapsed.c_str(), kText, LV_TEXT_ALIGN_RIGHT);
    } else {
        p.Text(kMargin, 94, 52, small, "LAYER", kMuted);
        p.Text(kMargin + 56, 94, half - 56, small, frame_.layers.c_str(), kText);
        p.Text(kMargin + half, 94, 76, small, "ELAPSED", kMuted);
        p.Text(kMargin + half + 76, 94, half - 76, small, frame_.elapsed.c_str(), kText, LV_TEXT_ALIGN_RIGHT);
    }

    const int thermal_y = portrait_ ? 137 : 113;
    p.Text(kMargin, thermal_y, half, small, "THERMAL", kMuted, LV_TEXT_ALIGN_LEFT, 1);
    p.Text(kMargin + half, thermal_y, half, small, "NOW / SET \xC2\xB0" "C", kMuted, LV_TEXT_ALIGN_RIGHT);

    auto draw_tool = [&](int i, int x, int y, int w, int h) {
        const bool active = i == frame_.active_tool;
        p.Box(x, y, w, h, active ? 0x102A25 : kSurface, active ? kGreen : kBorder);
        char name[] = {'T', static_cast<char>('0' + i), '\0'};
        const auto& nozzle = frame_.nozzles[i];
        if (portrait_) {
            p.Text(x + 6, y + 2, w - 12, small, name, active ? kGreen : kMuted);
            p.Text(x + 6, y + 15, w / 2, medium, nozzle.current.c_str(), kText);
            const auto target = "/ " + nozzle.target;
            p.Text(x + w / 2, y + 20, w / 2 - 6, small, target.c_str(), kMuted, LV_TEXT_ALIGN_RIGHT);
        } else {
            const auto values = nozzle.current + "/" + nozzle.target;
            const int text_y = y + (h - small->line_height) / 2;
            p.Text(x + 5, text_y, 23, small, name, active ? kGreen : kMuted);
            p.Text(x + 29, text_y, w - 34, small, values.c_str(), kText, LV_TEXT_ALIGN_RIGHT);
        }
    };

    if (portrait_) {
        const int bed_y = 155;
        p.Box(kMargin, bed_y, content_width, 29, kSurface, kBorder);
        p.Text(kMargin + 7, bed_y + 6, 48, small, "BED", kCyan);
        const auto values = frame_.bed.current + "/" + frame_.bed.target;
        p.Text(kMargin + 57, bed_y + 1, content_width - 64, medium, values.c_str(), kText, LV_TEXT_ALIGN_RIGHT);

        const int tool_width = (content_width - kGap) / 2;
        for (int i = 0; i < 4; ++i) {
            draw_tool(i, kMargin + (i % 2) * (tool_width + kGap), 188 + (i / 2) * 44, tool_width, 40);
        }
    } else {
        const int bed_y = 132;
        const int bed_width = 82;
        const int tool_width = (content_width - bed_width - 2 * kGap) / 2;
        p.Box(kMargin, bed_y, bed_width, 58, kSurface, kBorder);
        p.Text(kMargin + 6, bed_y + 3, bed_width - 12, small, "BED", kCyan);
        p.Text(kMargin + 6, bed_y + 17, bed_width - 12, medium, frame_.bed.current.c_str(), kText);
        const std::string target = "/ " + frame_.bed.target;
        p.Text(kMargin + 6, bed_y + 39, bed_width - 12, small, target.c_str(), kMuted);
        for (int i = 0; i < 4; ++i) {
            draw_tool(i, kMargin + bed_width + kGap + (i % 2) * (tool_width + kGap),
                      bed_y + (i / 2) * 31, tool_width, 27);
        }
    }
}
