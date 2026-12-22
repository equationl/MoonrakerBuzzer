# MoonrakerBuzzer

面向征辰科技 AI Camera 小智主板（`zhengchen-cam`、ESP32-S3、16 MB Flash、8 MB PSRAM）的打印机提示音固件。基于小智 2.2.6 定制源码，导入自 [CyberCrawlerWithXiaozhi 的 badda503 提交](https://github.com/equationl/CyberCrawlerWithXiaozhi/tree/badda50350d3246ee6107243950a518d17bc71b4/xiaozhi-esp32)。

保留该板型的摄像头、原有 AI 对话、音量调节、屏幕旋转、AEC 对话打断、USB Serial/JTAG 控制台和局域网 OTA 管理。打印机通过 Wi-Fi 连接，无需额外外设。

## 自动发现打印机

让小智和打印机连接同一个可互访的局域网。默认启用自动发现，无需填写打印机 IP。

小智根据 Wi-Fi 的 IPv4 地址和掩码扫描局域网，通过 80 和 7125 端口的 `/server/info` 确认 Moonraker，并读取 `/machine/system_info` 中的产品序列号或网络 MAC 来记住打印机。连上后自动保存地址和身份。

打印机关机、Klipper 暂未就绪或 IP 改变时，小智会检查原地址。旧地址确实失效后才搜索局域网，找不到时保留原配置并继续重试。如果已记录设备身份，只接受匹配的打印机。首次发现时会选择首个可读取的 Moonraker。

自动发现范围与 KlipperNoti 一致，较大的网络限制在小智所在的 /24 子网内。扫描在后台分批执行，失败后间隔约一分钟重新扫描。

### 管理网页

1. 浏览器打开小智的 IP 地址，例如 `http://192.168.1.50/`。USB 控制台也会输出 `OTA page ready: http://…:80/`。
2. 查看当前搜索状态、已发现地址、任务、进度、已打印时间、层数、温度以及可用的异常信息。
3. 如需指定打印机、关闭自动发现或调整提示音，输入原管理口令（当前默认 `xiaozhi-ota`，定义在 [config.h](../main/boards/zhengchen-cam/config.h)）后保存。
4. 如果 Moonraker 需要 API Key，填写对应的地址和 Key。免认证的局域网打印机可直接自动发现。

配置存储在小智的 NVS 中，重启后自动使用。开启自动发现时，清空已保存地址并保存可以重新选择打印机；关闭自动发现并清空地址可以停止监控。

## 提示音

| 打印机事件 | 原创方案 | 拓竹方案 |
| --- | --- | --- |
| 开始打印 | 轻快上升旋律 | 原有开始音 |
| 暂停 / 恢复 | 柔和停顿 / 短促跳跃 | 原有暂停音 / 恢复音 |
| 完成 / 取消 | 欢快庆祝旋律 / 平缓下降 | 拓竹 A1 mini 完工旋律 / 原有取消音 |
| 进料完成 / 退料完成 | 清脆上行 / 下行旋律 | 简短上行 / 下行蜂鸣音 |
| 失败、U1 异常通知 | 急促警报 | 原有报警音 |
| 连续失联 30 秒 / Klipper 恢复就绪 | 间歇下降 / 清脆上线音 | 原有离线音 / 恢复音 |

- 默认使用原创方案，包含 10 段独立合成的音效。拓竹方案中的恢复打印和重新上线共用原有恢复音，进料和退料完成使用新合成的独立音效。
- 管理网页的「打印机提示音方案」可选择原创或拓竹，输入管理口令并保存后生效。也可以通过语音指令切换。所选方案保存在 NVS 中，重启后继续使用。
- 两套音效均随应用固件嵌入，采用单声道、16 kHz、60 ms Opus 音频包。[printer_sounds](../main/boards/zhengchen-cam/printer_sounds/) 中的 `render_original.py` 可通过 Python 3 和 ffmpeg 重新生成原创音效，`render.py` 用于生成原有方案，目录内附有拓竹完工旋律的授权说明。
- 首次连接以当时状态和任务历史为基准。连接中断时进行重连，恢复后补查小智仍在运行期间错过的打印终态，避免重复播放同一任务的完成音。小智自身重启后重新建立历史基准。
- Snapmaker U1 的四个喷头分别通过 `filament_feed left` 和 `filament_feed right` 监控。观察到一次进料或退料操作进入成功终态才播放提示，覆盖自动及手动进料、退料，也包括打印期间的供料。预进料、加热完成、操作失败或取消以及首次连接时已有的终态均不播放进退料完成音；离线期间错过的进退料操作不会补播。
- 进行语音对话或 OTA 时会等待可播放的空闲时机。提示音使用小智现有喇叭音量，可以通过网页或语音开启和关闭。
- 网页中的「试听完成音」可将当前已保存方案的完工提示加入播放队列。

如果希望收到打印机关机的离线提示，须确保此时小智仍有电源。

## 语音查询

小智原有的云端对话通过 MCP 调用 `self.printer.get_status`，使用局域网最新有效读数。可以直接说：

- “小智，打印机现在在做什么？”
- “打印到百分之几了？还要多久？”
- “U1 热床和各喷头现在多少度？”
- “打印机为什么暂停了？”
- “关闭打印机提示音”或“开启打印机提示音”（`self.audio_speaker.set_printer_alerts`，仅调整小智本机设置）。
- “把打印机提示音切换成拓竹方案”或“切换回原创提示音”（`self.audio_speaker.set_printer_sound_scheme`，参数 `scheme` 分别为 `bambu` 或 `original`）。
- “现在使用哪套打印机提示音？”（状态查询返回当前 `sound_scheme`）。

剩余时间按当前进度和已打印时间粗略估算。过早或不可用的读数会省略。离线时会报告连接状态和最近更新时间。

打印机监控、状态网页和提示音只需局域网连接。语音识别和语音回答沿用小智的云端服务。

## 打印机状态屏

待机界面使用黑底监控面板，默认采用 240×320 竖屏布局，同时支持 320×240 横屏。之前保存的屏幕方向设置仍会被读取。

- 显示打印状态、当前文件、打印进度、层数、已打印时间和预计剩余时间。
- 显示热床（BED）及四个喷头（T0–T3）的当前和目标温度（°C），选中的喷头以绿色边框标记。
- 绿色表示打印中或已完成，青色表示待机或搜索，黄色表示暂停或等待，红色表示离线或失败。断线后无效读数以 `--` 显示，底部滚动显示连接状态或异常消息。`RX` 表示距离最近一次有效读数的时间。
- 读数与管理网页、MCP 查询共享 Moonraker 监控数据。进入语音对话、配网、升级和相机预览时会显示相应交互界面，返回待机后自动显示打印机状态。

## 只读访问与常开模式

打印机访问仅允许 HTTP GET 的 `/server/info`、`/machine/system_info`，以及 WebSocket 的 `printer.objects.query`、`printer.objects.subscribe`、`server.history.list`。打印机 MCP 工具仅提供 `self.printer.get_status`。通用 URL 工具会阻止访问局域网地址，避免通过图片上传、下载等入口向打印机发送任意请求。小智的本机音量、显示、提示音和局域网 OTA 管理仍可使用。

设备在持续供电时保持运行。打印机在线且正在打印或暂停时屏幕保持常亮，已自动熄屏时恢复保存的亮度。打印完成、取消、失败或离线后，重新开始计算待机时间，空闲五分钟自动关闭屏幕背光。语音唤醒、Wi-Fi、打印机监控和提示音继续工作。按实体按键或进入语音对话会恢复之前保存的亮度。管理网页的运行诊断可查看当前背光与自动熄屏状态。

## 编译与更新

使用 ESP-IDF **v5.5.4**，激活其开发环境后，在项目根目录执行原有板型打包脚本：

```bash
python scripts/release.py zhengchen-cam
```

板型配置位于 [config.json](../main/boards/zhengchen-cam/config.json)，脚本会选择 ESP32-S3 和对应的 AEC、PSRAM、USB 控制台等配置。

- 应用固件 `build/xiaozhi.bin`，适用于已有兼容小智 v2 分区的局域网 OTA。
- 完整镜像 `build/merged-binary.bin`，包含启动引导、分区表、应用和 Assets，可用于 USB 烧录。

通过局域网 OTA 时，在小智空闲状态下上传应用固件。OTA 写入备用应用分区并重启，保留 NVS 中的 Wi-Fi 配网、绑定信息和打印机配置。首次安装或无法访问 OTA 时，可以使用同一 ESP-IDF 环境，选择小智所在的串口，执行 `idf.py -p <串口> flash`。

该定制板型的固件通过局域网 OTA 或 USB 手工更新。为避免小智云端自动安装通用版本覆盖打印机功能，云端版本检查和激活仍执行，收到新版固件时跳过自动安装。

## 状态逻辑测试

状态机和发现逻辑可在开发电脑使用 ESP-IDF 内的 cJSON 运行测试，覆盖状态合并、启动基准、暂停恢复、任务终态和异常去重、进退料完成及去重、断线宽限、历史补查、终态后备处理、子网范围和设备身份识别。

```bash
test_dir=$(mktemp -d)
cjson="$IDF_PATH/components/json/cJSON"
cc -I"$cjson" -c "$cjson/cJSON.c" -o "$test_dir/cjson.o"
c++ -std=c++17 -I"$cjson" -Imain/boards/zhengchen-cam \
    tests/printer_state_test.cc main/boards/zhengchen-cam/printer_state.cc \
    "$test_dir/cjson.o" -o "$test_dir/printer_state_test"
"$test_dir/printer_state_test"
c++ -std=c++17 -I"$cjson" -Imain/boards/zhengchen-cam \
    tests/printer_discovery_test.cc main/boards/zhengchen-cam/printer_discovery_data.cc \
    "$test_dir/cjson.o" -o "$test_dir/printer_discovery_test"
"$test_dir/printer_discovery_test"
```
