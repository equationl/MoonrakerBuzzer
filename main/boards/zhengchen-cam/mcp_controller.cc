#include <cJSON.h>
#include <esp_log.h>

#include <cstring>

#include "application.h"
#include "board.h"
#include "config.h"
#include "mcp_server.h"
#include "sdkconfig.h"
#include "settings.h"
#include "display.h"

#define TAG "MCPController"

class MCPController {
public:
    MCPController() {
        RegisterMcpTools();
        ESP_LOGI(TAG, "注册MCP工具");
    }

	void RegisterMcpTools() {
        auto& mcp_server = McpServer::GetInstance();
		ESP_LOGI(TAG, "开始注册MCP工具...");

	mcp_server.AddTool(
        "self.AEC.set_mode", 
        "设置AEC对话打断模式。当用户意图切换对话打断模式时或者用户觉得ai对话容易被打断时或者用户觉得无法实现对话打断时都使用此工具。\n"
        "参数：\n"
        "   `mode`: 对话打断模式，可选值只有`kAecOff`(关闭）和`kAecOnDeviceSide`（开启）\n"
        "返回值：\n"
        "   反馈状态信息，不需要确认，立即播报相关数据\n",
        PropertyList({
            Property("mode", kPropertyTypeString)
        }), 
        [](const PropertyList& properties) -> ReturnValue {
            auto mode = properties["mode"].value<std::string>();
            auto& app = Application::GetInstance();
            if (mode == "kAecOff") {
                app.SetAecMode(kAecOff);
                return "{\"success\": true, \"message\": \"AEC对话打断模式已关闭\"}";
            } else if (mode == "kAecOnDeviceSide") {
#if CONFIG_USE_DEVICE_AEC
                app.SetAecMode(kAecOnDeviceSide);
                return "{\"success\": true, \"message\": \"AEC对话打断模式已开启\"}";
#else
                return "{\"success\": false, \"message\": \"当前固件未编译设备端AEC，请启用CONFIG_USE_DEVICE_AEC\"}";
#endif
            }
            return "{\"success\": false, \"message\": \"无效的AEC模式参数\"}";
        }
    );

    mcp_server.AddTool(
        "self.AEC.get_mode",
        "获取AEC对话打断模式状态。当用户意图获取对话打断模式状态时使用此工具。\n"
        "返回值：\n"
        "   反馈状态信息，不需要确认，立即播报相关数据\n",
        PropertyList(),  
        [](const PropertyList&) -> ReturnValue {
            auto& app = Application::GetInstance();
            const bool is_currently_off = (app.GetAecMode() == kAecOff);
           if (is_currently_off) {
                return "{\"success\": true, \"message\": \"AEC对话打断模式处于关闭状态\"}";
            }else {
                return "{\"success\": true, \"message\": \"AEC对话打断模式处于开启状态\"}";
            }
        }
    );
	
    mcp_server.AddTool(
        "self.screen.set_orientation",
        "切换屏幕显示方向。当用户想要横屏或竖屏显示时使用此工具。切换后设备会自动重启。\n"
        "参数：\n"
        "   `orientation`: `landscape`（横屏）或`portrait`（竖屏）\n",
        PropertyList({
            Property("orientation", kPropertyTypeString)
        }),
        [](const PropertyList& properties) -> ReturnValue {
            auto orientation = properties["orientation"].value<std::string>();
            bool landscape;
            if (orientation == "landscape") {
                landscape = true;
            } else if (orientation == "portrait") {
                landscape = false;
            } else {
                return "{\"success\": false, \"message\": \"无效的方向参数，请使用landscape或portrait\"}";
            }

            auto& board = Board::GetInstance();
            if (board.IsDisplayLandscape() == landscape) {
                return landscape
                    ? "{\"success\": true, \"message\": \"当前已经是横屏模式\"}"
                    : "{\"success\": true, \"message\": \"当前已经是竖屏模式\"}";
            }
            board.SwitchDisplayOrientation(landscape);
            return landscape
                ? "{\"success\": true, \"message\": \"屏幕方向已保存为横屏，设备正在重启\"}"
                : "{\"success\": true, \"message\": \"屏幕方向已保存为竖屏，设备正在重启\"}";
        }
    );

    mcp_server.AddTool(
        "self.screen.get_orientation",
        "获取当前屏幕显示方向。当用户想知道当前是横屏还是竖屏时使用此工具。\n",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            return Board::GetInstance().IsDisplayLandscape()
                ? "{\"success\": true, \"message\": \"当前屏幕为横屏模式\"}"
                : "{\"success\": true, \"message\": \"当前屏幕为竖屏模式\"}";
        }
    );

    mcp_server.AddTool(
        "self.res.esp_restart",
        "重启设备。当用户意图重启设备时使用此工具。\n",
        PropertyList(),  
        [](const PropertyList&) -> ReturnValue {
            vTaskDelay(pdMS_TO_TICKS(1000));
            // Reboot the device
            esp_restart();
            return true;
        }
    );

        ESP_LOGI(TAG, "MCP工具注册完成");
    }

};

static MCPController* g_mcp_controller = nullptr;

void InitializeMCPController() {
    if (g_mcp_controller == nullptr) {
        g_mcp_controller = new MCPController();
        ESP_LOGI(TAG, "注册MCP工具");
    }
}
