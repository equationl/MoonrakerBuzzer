#pragma once

#include "lcd_display.h"
#include "printer_dashboard.h"

// The printer dashboard is the standby page. All interactive screens continue
// to use the normal small-device LCD display and notification APIs.
class PrinterLcdDisplay : public SpiLcdDisplay {
public:
    PrinterLcdDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                      int width, int height, int offset_x, int offset_y,
                      bool mirror_x, bool mirror_y, bool swap_xy);
    ~PrinterLcdDisplay() override;

    void SetupUI() override;
    void UpdateStatusBar(bool update_all = false) override;
    void SetStatus(const char* status) override;
    void SetChatMessage(const char* role, const char* content) override;
    void ClearChatMessages() override;
    void SetPreviewImage(std::unique_ptr<LvglImage> image) override;
    void SetTheme(Theme* theme) override;

private:
    bool ShouldShowDashboard() const;
    void RefreshDashboard(bool refresh_reading);
    void StyleSystemBar(bool dashboard_visible);

    std::unique_ptr<PrinterDashboard> dashboard_;
};
