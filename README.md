# MoonrakerBuzzer

基于小智 ESP32 的 Klipper/Moonraker 打印机状态提醒终端。使用小智主板自带的屏幕、喇叭和 Wi-Fi，即可监控同一局域网中的 3D 打印机，并通过提示音和语音查询了解打印进度。

本项目基于小智 2.2.6 定制源码开发，当前新增功能适配**征辰科技 AI Camera 小智主板（`zhengchen-cam`，ESP32-S3、16 MB Flash、8 MB PSRAM）**，已搭配 Snapmaker U1 实机验证打印机监控、局域网 OTA 及两套方案的完成音试听。保留小智的 AI 对话、摄像头、语音唤醒及 AEC 对话打断等功能。

## 本项目新增与改进

- **自动发现打印机**并记录地址和设备身份，打印机 IP 变化后自动在局域网中找回并重连。
- **打印状态提醒**覆盖开始、暂停、恢复、完成、取消、异常、离线和重新上线。支持断线重连后补查任务终态，避免重复播放。
- **两套提示音方案**包含默认的 8 段独立合成原创音效和原有拓竹音效，可通过语音或网页切换，设置重启后保留。
- **打印机状态屏**显示文件名、进度、已打印时间、预计剩余时间、层数、热床及各喷头温度，支持竖屏和横屏。打印或暂停期间保持屏幕常亮，空闲五分钟后熄灭背光。
- **语音查询**通过小智的 MCP 工具提供打印状态、进度、温度及异常信息，也可调整小智的提示音设置。打印机接口仅提供只读查询。
- **管理网页与固件 OTA**支持查看状态、配置打印机、试听音效和局域网升级。OTA 保留 Wi-Fi 配网、设备绑定及打印机设置。
- **语音稳定性改进**优化该板型的音频任务内存分配，修复内部内存不足导致唤醒后无法正常交互的问题。使用本项目的局域网 OTA 或 USB 更新固件，避免云端通用固件自动覆盖定制功能。

## 快速开始

### 1. 编译与烧录固件

安装并激活 ESP-IDF **v5.5.4** 开发环境，在本项目根目录执行以下命令。

```bash
python scripts/release.py zhengchen-cam
```

编译完成后可使用以下固件文件。

- `build/xiaozhi.bin` 为应用固件，适用于已安装本项目并使用兼容小智 v2 分区的设备，可在管理网页上传升级。
- `build/merged-binary.bin` 为包含启动引导、分区表、应用及 Assets 的完整镜像，可用于 USB 烧录。

首次安装可连接小智的 USB 串口，在开发环境中执行 `idf.py -p <串口> flash`。已有本项目 OTA 管理网页的设备，等待小智空闲后上传新的 `xiaozhi.bin` 即可。

**管理口令与网络**

当前管理网页使用编译时配置的 `OTA_WEB_PASSWORD`，定义在 [config.h](main/boards/zhengchen-cam/config.h)。部署前请在不提交到 Git 的本地编译副本中更换管理口令。管理网页使用局域网 HTTP，请在可信网络中使用，避免将设备管理端口暴露到公网。

### 2. 连接打印机与使用管理网页

1. 正常完成小智配网，使小智与打印机连接到同一可互访的局域网。
2. 在浏览器中打开小智的局域网 IP 地址。USB 控制台也会显示管理网页的访问地址。
3. 自动发现默认启用，首次发现时连接可访问的 Moonraker。也可输入指定的 Moonraker IP 或主机名及端口，并输入管理口令保存配置。
4. 若 Moonraker 需要 API Key，在网页中填写即可，Key 与打印机配置保存在小智本机。
5. 在「打印机提示音方案」中选择原创或拓竹，保存后点击「试听完成音」，实际播放当前选中方案。

打印提醒、状态屏和管理网页可在局域网内运行。语音识别及回答继续使用小智原有的云端服务。若希望收到打印机关机后的离线提醒，请保持小智独立供电。

### 3. 语音使用示例

- “小智，打印机现在在做什么？”
- “打印到百分之几了？还要多久？”
- “打印机为什么暂停了？”
- “热床和各个喷头的温度是多少？”
- “把打印机提示音切换成拓竹方案。”
- “切换回原创提示音。”
- “开启打印机提示音”或“关闭打印机提示音”。

更多配置说明、提示音事件、状态屏、编译及测试步骤见 [MoonrakerBuzzer 使用文档](docs/moonraker-buzzer.md)。

## 来源与许可

本项目基于开源 [小智 ESP32](https://github.com/78/xiaozhi-esp32) 开发，板型定制代码来自 [CyberCrawlerWithXiaozhi](https://github.com/equationl/CyberCrawlerWithXiaozhi/tree/badda50350d3246ee6107243950a518d17bc71b4/xiaozhi-esp32)，保留原项目的 [MIT 许可证](LICENSE) 和下方原始文档。

原创提示音的生成源码位于 [printer_sounds/render_original.py](main/boards/zhengchen-cam/printer_sounds/render_original.py)。拓竹方案中的 A1 mini 完工旋律采用 Bambu Studio 的 M1006 乐谱，仓库包含原谱、生成脚本、[素材来源说明](main/boards/zhengchen-cam/printer_sounds/BambuStudio-finish-melody.txt)及 [AGPL-3.0 许可证](main/boards/zhengchen-cam/printer_sounds/BambuStudio-AGPL-3.0.txt)。第三方素材适用相应的许可条款。

---

以下保留上游小智项目原始介绍，其他板型及历史版本说明对应上游项目。

# An MCP-based Chatbot

(English | [中文](README_zh.md) | [日本語](README_ja.md))

**MoonrakerBuzzer (zhengchen-cam):** [Setup, printer alerts, voice queries and firmware build (中文)](docs/moonraker-buzzer.md)

## Introduction

👉 [Human: Give AI a camera vs AI: Instantly finds out the owner hasn't washed hair for three days【bilibili】](https://www.bilibili.com/video/BV1bpjgzKEhd/)

👉 [Handcraft your AI girlfriend, beginner's guide【bilibili】](https://www.bilibili.com/video/BV1XnmFYLEJN/)

As a voice interaction entry, the XiaoZhi AI chatbot leverages the AI capabilities of large models like Qwen / DeepSeek, and achieves multi-terminal control via the MCP protocol.

<img src="docs/mcp-based-graph.jpg" alt="Control everything via MCP" width="320">

## Version Notes

The current v2 version is incompatible with the v1 partition table, so it is not possible to upgrade from v1 to v2 via OTA. For partition table details, see [partitions/v2/README.md](partitions/v2/README.md).

All hardware running v1 can be upgraded to v2 by manually flashing the firmware.

The stable version of v1 is 1.9.2. You can switch to v1 by running `git checkout v1`. The v1 branch will be maintained until February 2026.

### Features Implemented

- Wi-Fi / ML307 Cat.1 4G
- Offline voice wake-up [ESP-SR](https://github.com/espressif/esp-sr)
- Supports two communication protocols ([Websocket](docs/websocket.md) or MQTT+UDP)
- Uses OPUS audio codec
- Voice interaction based on streaming ASR + LLM + TTS architecture
- Speaker recognition, identifies the current speaker [3D Speaker](https://github.com/modelscope/3D-Speaker)
- OLED / LCD display, supports emoji display
- Battery display and power management
- Multi-language support (Chinese, English, Japanese)
- Supports ESP32-C3, ESP32-S3, ESP32-P4 chip platforms
- Device-side MCP for device control (Speaker, LED, Servo, GPIO, etc.)
- Cloud-side MCP to extend large model capabilities (smart home control, PC desktop operation, knowledge search, email, etc.)
- Customizable wake words, fonts, emojis, and chat backgrounds with online web-based editing ([Custom Assets Generator](https://github.com/78/xiaozhi-assets-generator))

## Hardware

### Breadboard DIY Practice

See the Feishu document tutorial:

👉 ["XiaoZhi AI Chatbot Encyclopedia"](https://ccnphfhqs21z.feishu.cn/wiki/F5krwD16viZoF0kKkvDcrZNYnhb?from=from_copylink)

Breadboard demo:

![Breadboard Demo](docs/v1/wiring2.jpg)

### Supports 70+ Open Source Hardware (Partial List)

- <a href="https://oshwhub.com/li-chuang-kai-fa-ban/li-chuang-shi-zhan-pai-esp32-s3-kai-fa-ban" target="_blank" title="LiChuang ESP32-S3 Development Board">LiChuang ESP32-S3 Development Board</a>
- <a href="https://github.com/espressif/esp-box" target="_blank" title="Espressif ESP32-S3-BOX3">Espressif ESP32-S3-BOX3</a>
- <a href="https://docs.m5stack.com/zh_CN/core/CoreS3" target="_blank" title="M5Stack CoreS3">M5Stack CoreS3</a>
- <a href="https://docs.m5stack.com/en/atom/Atomic%20Echo%20Base" target="_blank" title="AtomS3R + Echo Base">M5Stack AtomS3R + Echo Base</a>
- <a href="https://gf.bilibili.com/item/detail/1108782064" target="_blank" title="Magic Button 2.4">Magic Button 2.4</a>
- <a href="https://www.waveshare.net/shop/ESP32-S3-Touch-AMOLED-1.8.htm" target="_blank" title="Waveshare ESP32-S3-Touch-AMOLED-1.8">Waveshare ESP32-S3-Touch-AMOLED-1.8</a>
- <a href="https://github.com/Xinyuan-LilyGO/T-Circle-S3" target="_blank" title="LILYGO T-Circle-S3">LILYGO T-Circle-S3</a>
- <a href="https://oshwhub.com/tenclass01/xmini_c3" target="_blank" title="XiaGe Mini C3">XiaGe Mini C3</a>
- <a href="https://oshwhub.com/movecall/cuican-ai-pendant-lights-up-y" target="_blank" title="Movecall CuiCan ESP32S3">CuiCan AI Pendant</a>
- <a href="https://github.com/WMnologo/xingzhi-ai" target="_blank" title="WMnologo-Xingzhi-1.54">WMnologo-Xingzhi-1.54TFT</a>
- <a href="https://www.seeedstudio.com/SenseCAP-Watcher-W1-A-p-5979.html" target="_blank" title="SenseCAP Watcher">SenseCAP Watcher</a>
- <a href="https://www.bilibili.com/video/BV1BHJtz6E2S/" target="_blank" title="ESP-HI Low Cost Robot Dog">ESP-HI Low Cost Robot Dog</a>

<div style="display: flex; justify-content: space-between;">
  <a href="docs/v1/lichuang-s3.jpg" target="_blank" title="LiChuang ESP32-S3 Development Board">
    <img src="docs/v1/lichuang-s3.jpg" width="240" />
  </a>
  <a href="docs/v1/espbox3.jpg" target="_blank" title="Espressif ESP32-S3-BOX3">
    <img src="docs/v1/espbox3.jpg" width="240" />
  </a>
  <a href="docs/v1/m5cores3.jpg" target="_blank" title="M5Stack CoreS3">
    <img src="docs/v1/m5cores3.jpg" width="240" />
  </a>
  <a href="docs/v1/atoms3r.jpg" target="_blank" title="AtomS3R + Echo Base">
    <img src="docs/v1/atoms3r.jpg" width="240" />
  </a>
  <a href="docs/v1/magiclick.jpg" target="_blank" title="Magic Button 2.4">
    <img src="docs/v1/magiclick.jpg" width="240" />
  </a>
  <a href="docs/v1/waveshare.jpg" target="_blank" title="Waveshare ESP32-S3-Touch-AMOLED-1.8">
    <img src="docs/v1/waveshare.jpg" width="240" />
  </a>
  <a href="docs/v1/lilygo-t-circle-s3.jpg" target="_blank" title="LILYGO T-Circle-S3">
    <img src="docs/v1/lilygo-t-circle-s3.jpg" width="240" />
  </a>
  <a href="docs/v1/xmini-c3.jpg" target="_blank" title="XiaGe Mini C3">
    <img src="docs/v1/xmini-c3.jpg" width="240" />
  </a>
  <a href="docs/v1/movecall-cuican-esp32s3.jpg" target="_blank" title="CuiCan">
    <img src="docs/v1/movecall-cuican-esp32s3.jpg" width="240" />
  </a>
  <a href="docs/v1/wmnologo_xingzhi_1.54.jpg" target="_blank" title="WMnologo-Xingzhi-1.54">
    <img src="docs/v1/wmnologo_xingzhi_1.54.jpg" width="240" />
  </a>
  <a href="docs/v1/sensecap_watcher.jpg" target="_blank" title="SenseCAP Watcher">
    <img src="docs/v1/sensecap_watcher.jpg" width="240" />
  </a>
  <a href="docs/v1/esp-hi.jpg" target="_blank" title="ESP-HI Low Cost Robot Dog">
    <img src="docs/v1/esp-hi.jpg" width="240" />
  </a>
</div>

## Software

### Firmware Flashing

For beginners, it is recommended to use the firmware that can be flashed without setting up a development environment.

The firmware connects to the official [xiaozhi.me](https://xiaozhi.me) server by default. Personal users can register an account to use the Qwen real-time model for free.

👉 [Beginner's Firmware Flashing Guide](https://ccnphfhqs21z.feishu.cn/wiki/Zpz4wXBtdimBrLk25WdcXzxcnNS)

### Development Environment

- Cursor or VSCode
- Install ESP-IDF plugin, select SDK version 5.4 or above
- Linux is better than Windows for faster compilation and fewer driver issues
- This project uses Google C++ code style, please ensure compliance when submitting code

### Developer Documentation

- [Custom Board Guide](docs/custom-board.md) - Learn how to create custom boards for XiaoZhi AI
- [MCP Protocol IoT Control Usage](docs/mcp-usage.md) - Learn how to control IoT devices via MCP protocol
- [MCP Protocol Interaction Flow](docs/mcp-protocol.md) - Device-side MCP protocol implementation
- [MQTT + UDP Hybrid Communication Protocol Document](docs/mqtt-udp.md)
- [A detailed WebSocket communication protocol document](docs/websocket.md)

## Large Model Configuration

If you already have a XiaoZhi AI chatbot device and have connected to the official server, you can log in to the [xiaozhi.me](https://xiaozhi.me) console for configuration.

👉 [Backend Operation Video Tutorial (Old Interface)](https://www.bilibili.com/video/BV1jUCUY2EKM/)

## Related Open Source Projects

For server deployment on personal computers, refer to the following open-source projects:

- [xinnan-tech/xiaozhi-esp32-server](https://github.com/xinnan-tech/xiaozhi-esp32-server) Python server
- [joey-zhou/xiaozhi-esp32-server-java](https://github.com/joey-zhou/xiaozhi-esp32-server-java) Java server
- [AnimeAIChat/xiaozhi-server-go](https://github.com/AnimeAIChat/xiaozhi-server-go) Golang server
- [hackers365/xiaozhi-esp32-server-golang](https://github.com/hackers365/xiaozhi-esp32-server-golang) Golang server

Other client projects using the XiaoZhi communication protocol:

- [huangjunsen0406/py-xiaozhi](https://github.com/huangjunsen0406/py-xiaozhi) Python client
- [TOM88812/xiaozhi-android-client](https://github.com/TOM88812/xiaozhi-android-client) Android client
- [100askTeam/xiaozhi-linux](http://github.com/100askTeam/xiaozhi-linux) Linux client by 100ask
- [78/xiaozhi-sf32](https://github.com/78/xiaozhi-sf32) Bluetooth chip firmware by Sichuan
- [QuecPython/solution-xiaozhiAI](https://github.com/QuecPython/solution-xiaozhiAI) QuecPython firmware by Quectel

Custom Assets Tools:

- [78/xiaozhi-assets-generator](https://github.com/78/xiaozhi-assets-generator) Custom Assets Generator (Wake words, fonts, emojis, backgrounds)

## About the Project

This is an open-source ESP32 project, released under the MIT license, allowing anyone to use it for free, including for commercial purposes.

We hope this project helps everyone understand AI hardware development and apply rapidly evolving large language models to real hardware devices.

If you have any ideas or suggestions, please feel free to raise Issues or join our [Discord](https://discord.gg/C759fGMBcZ) or QQ group: 994694848

## Star History

<a href="https://star-history.com/#78/xiaozhi-esp32&Date">
 <picture>
   <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/svg?repos=78/xiaozhi-esp32&type=Date&theme=dark" />
   <source media="(prefers-color-scheme: light)" srcset="https://api.star-history.com/svg?repos=78/xiaozhi-esp32&type=Date" />
   <img alt="Star History Chart" src="https://api.star-history.com/svg?repos=78/xiaozhi-esp32&type=Date" />
 </picture>
</a>
