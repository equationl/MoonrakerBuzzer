#include "printer_lcd_display.h"

#include "application.h"
#include "assets/lang_config.h"
#include "lvgl_theme.h"
#include "printer_monitor.h"
#include "settings.h"

#include <cstring>
#include <new>

LV_FONT_DECLARE(font_awesome_16_4);
LV_FONT_DECLARE(font_puhui_14_1);

PrinterLcdDisplay::PrinterLcdDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                                     int width, int height, int offset_x, int offset_y,
                                     bool mirror_x, bool mirror_y, bool swap_xy)
    : SpiLcdDisplay(panel_io, panel, width, height, offset_x, offset_y, mirror_x, mirror_y, swap_xy, 0x0000) {
    Settings settings("display", false);
    auto& themes = LvglThemeManager::GetInstance();
    current_theme_ = themes.GetTheme(settings.GetString("theme", "dark"));
    if (!current_theme_) current_theme_ = themes.GetTheme("dark");
}

PrinterLcdDisplay::~PrinterLcdDisplay() {
    DisplayLockGuard lock(this);
    dashboard_.reset();
}

void PrinterLcdDisplay::SetupUI() {
    if (IsSetupUICalled()) return;
    SpiLcdDisplay::SetupUI();

    DisplayLockGuard lock(this);
    dashboard_ = std::make_unique<PrinterDashboard>(lv_screen_active(), width_, height_);

    // Keep the standard system messages and low-battery warning on top of
    // the dashboard. The system status bar occupies the reserved top strip.
    if (bottom_bar_) lv_obj_move_to_index(bottom_bar_, -1);
    if (low_battery_popup_) lv_obj_move_to_index(low_battery_popup_, -1);
}

bool PrinterLcdDisplay::ShouldShowDashboard() const {
    const auto state = Application::GetInstance().GetDeviceState();
    if (state != kDeviceStateIdle && state != kDeviceStateActivating) return false;

    // LAN monitoring is useful while the cloud service is still connecting,
    // but an activation code must be shown on the original screen.
    if (state == kDeviceStateActivating &&
        strcmp(lv_label_get_text(status_label_), Lang::Strings::ACTIVATION) == 0) {
        return false;
    }
    if (preview_image_ && !lv_obj_has_flag(preview_image_, LV_OBJ_FLAG_HIDDEN)) return false;
#if CONFIG_USE_WECHAT_MESSAGE_STYLE
    if (content_ && lv_obj_get_child_count(content_) != 0) return false;
#endif
    return true;
}

void PrinterLcdDisplay::RefreshDashboard(bool refresh_reading) {
    DisplayLockGuard lock(this);
    if (!dashboard_) return;

    const bool was_visible = dashboard_->IsVisible();
    bool visible = ShouldShowDashboard();
    if (visible && (refresh_reading || !was_visible)) {
        try {
            dashboard_->Update(PrinterMonitor::GetInstance().GetSnapshot(), esp_timer_get_time() / 1000);
        } catch (const std::bad_alloc&) {
            // Keep the voice UI available and retry on the next clock tick.
            ESP_LOGW("PrinterDisplay", "Insufficient memory to update dashboard");
            visible = false;
        }
    }
    if (visible != was_visible) {
        StyleSystemBar(visible);
        dashboard_->SetVisible(visible);
    }
}

void PrinterLcdDisplay::UpdateStatusBar(bool update_all) {
    SpiLcdDisplay::UpdateStatusBar(update_all);
    RefreshDashboard(true);
}

void PrinterLcdDisplay::SetStatus(const char* status) {
    DisplayLockGuard lock(this);
    SpiLcdDisplay::SetStatus(status);
    RefreshDashboard(false);
}

void PrinterLcdDisplay::SetChatMessage(const char* role, const char* content) {
    DisplayLockGuard lock(this);
    SpiLcdDisplay::SetChatMessage(role, content);
    RefreshDashboard(false);
}

void PrinterLcdDisplay::ClearChatMessages() {
    DisplayLockGuard lock(this);
    SpiLcdDisplay::ClearChatMessages();
    RefreshDashboard(false);
}

void PrinterLcdDisplay::SetPreviewImage(std::unique_ptr<LvglImage> image) {
    DisplayLockGuard lock(this);
    SpiLcdDisplay::SetPreviewImage(std::move(image));
    RefreshDashboard(false);
}

void PrinterLcdDisplay::SetTheme(Theme* theme) {
    if (!IsSetupUICalled()) {
        Display::SetTheme(theme);
        return;
    }
    DisplayLockGuard lock(this);
    SpiLcdDisplay::SetTheme(theme);
    if (dashboard_) StyleSystemBar(dashboard_->IsVisible());
}

void PrinterLcdDisplay::StyleSystemBar(bool dashboard_visible) {
    auto* theme = static_cast<LvglTheme*>(current_theme_);
    const auto text_color = dashboard_visible ? lv_color_hex(0x8BA5A6) : theme->text_color();
    const auto background = dashboard_visible ? lv_color_black() : theme->background_color();
    const auto* text_font = dashboard_visible ? &font_puhui_14_1 : theme->text_font()->font();
    const auto* icon_font = dashboard_visible ? &font_awesome_16_4 :
        (text_font->line_height >= 40 ? theme->large_icon_font()->font() : theme->icon_font()->font());
    const auto bar_height = dashboard_visible ? PrinterDashboard::kSystemBarHeight : LV_SIZE_CONTENT;
    const int padding = dashboard_visible ? 0 : theme->spacing(2);

    lv_obj_set_height(top_bar_, bar_height);
    lv_obj_set_style_pad_top(top_bar_, padding, 0);
    lv_obj_set_style_pad_bottom(top_bar_, padding, 0);
    lv_obj_set_style_bg_color(top_bar_, background, 0);
    lv_obj_set_style_bg_opa(top_bar_, dashboard_visible ? LV_OPA_COVER : LV_OPA_50, 0);
    for (auto* icon : {network_label_, mute_label_, battery_label_}) {
        lv_obj_set_style_text_font(icon, icon_font, 0);
        lv_obj_set_style_text_color(icon, text_color, 0);
    }

    lv_obj_set_height(status_bar_, bar_height);
    lv_obj_set_style_pad_top(status_bar_, padding, 0);
    lv_obj_set_style_pad_bottom(status_bar_, padding, 0);
#if CONFIG_USE_WECHAT_MESSAGE_STYLE
    const int normal_width = width_ * 8 / 10;
#else
    const int normal_width = width_ * 3 / 4;
#endif
    for (auto* label : {status_label_, notification_label_}) {
        lv_obj_set_width(label, dashboard_visible ? width_ - 96 : normal_width);
        lv_obj_set_style_text_font(label, text_font, 0);
        lv_obj_set_style_text_color(label, text_color, 0);
    }
    if (dashboard_visible) lv_obj_set_style_text_color(notification_label_, lv_color_hex(0xE4F1EE), 0);
    lv_label_set_long_mode(notification_label_, dashboard_visible ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_WRAP);
}
