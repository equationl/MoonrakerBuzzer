#include "ota_web_server.h"

#include "application.h"
#include "board.h"
#include "config.h"
#include "printer_monitor.h"
#include "screen_idle.h"

#include <cJSON.h>
#include <esp_timer.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <string>

#include <esp_app_format.h>
#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <wifi_manager.h>

namespace {

constexpr char kTag[] = "OtaWeb";
constexpr size_t kReceiveBufferSize = 4096;
constexpr int kMaxConsecutiveTimeouts = 5;

const char kIndexHtml[] = R"HTML(<!doctype html>
<html lang="zh-CN">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width,initial-scale=1">
  <title>小智打印机提醒和固件升级</title>
  <style>
    :root{color-scheme:light dark;font-family:system-ui,"Microsoft YaHei",sans-serif}
    body{margin:0;background:#eef2f7;color:#18212f}.card{max-width:620px;margin:8vh auto;padding:28px;background:#fff;border-radius:18px;box-shadow:0 12px 40px #20304a22}
    h1{margin:0 0 10px;font-size:25px}.hint{color:#596579;line-height:1.65}.warning{padding:12px 14px;background:#fff4d6;border-radius:10px;color:#765600}
    label{display:block;margin:18px 0 7px;font-weight:600}input,select{box-sizing:border-box;width:100%;padding:11px;border:1px solid #b8c1ce;border-radius:9px;background:#fff;color:#18212f}
    button{width:100%;margin-top:20px;padding:12px;border:0;border-radius:9px;background:#1769e0;color:#fff;font-weight:700;font-size:16px;cursor:pointer}button:disabled{opacity:.55;cursor:not-allowed}
    input[type=checkbox]{width:auto;margin:0 7px 0 0}.check{font-weight:400;display:flex;align-items:center}.actions{display:flex;gap:8px;flex-wrap:wrap}.actions button{flex:1;min-width:115px;margin-top:10px}.diag{overflow-wrap:anywhere}
    progress{width:100%;height:18px;margin-top:18px}.status{min-height:24px;margin-top:12px;white-space:pre-wrap}.meta,.diag{font-family:ui-monospace,monospace;font-size:13px;white-space:pre-wrap}.diag{padding:12px;background:#eef2f7;border-radius:9px}
    @media(prefers-color-scheme:dark){body{background:#111827;color:#e5e7eb}.card{background:#1f2937}.hint{color:#b6c0ce}.warning{background:#463b1e;color:#ffe9a8}.diag{background:#111827;color:#e5e7eb}input,select{background:#111827;color:#e5e7eb;border-color:#4b5563}}
  </style>
</head>
<body><main class="card">
  <h1>小智管理</h1>
  <label for="password">管理口令（保存配置、试听、OTA 升级）</label>
  <input id="password" type="password" autocomplete="current-password" placeholder="请输入 OTA 口令">
  <h2>打印机提醒</h2>
  <div id="printerStatus" class="diag">正在读取打印机状态……</div>
  <label class="check"><input type="checkbox" id="autoDiscovery" checked>自动搜索并连接局域网打印机</label>
  <label for="printerAddress">Moonraker 地址（可选）</label>
  <input id="printerAddress" type="text" maxlength="128" placeholder="192.168.1.20 或 192.168.1.20:7125">
  <p class="hint">自动发现会保存已连接的打印机，并在它的 IP 变化时重新搜索。清空地址并保存可重新选择打印机；关闭自动发现且留空地址可停止监控。</p>
  <label for="printerKey">Moonraker API Key（可选）</label>
  <input id="printerKey" type="password" maxlength="128" autocomplete="off" placeholder="局域网免认证可留空">
  <label class="check"><input type="checkbox" id="clearKey">清除已保存的 API Key</label>
  <label class="check"><input type="checkbox" id="printerSound" checked>自动播放打印机提示音</label>
  <label for="printerSoundScheme">打印机提示音方案</label>
  <select id="printerSoundScheme">
    <option value="original">原创</option>
    <option value="bambu">拓竹（原方案）</option>
  </select>
  <p class="hint">保存配置后生效，试听将播放当前已保存方案的完成音。</p>
  <div class="actions">
    <button id="savePrinter" type="button">保存配置</button>
    <button id="refreshPrinter" type="button">刷新状态</button>
    <button id="testPrinter" type="button">试听完成音</button>
  </div>
  <div id="printerFeedback" class="status"></div>
  <h2>固件 OTA 升级</h2>
  <p class="hint">仅上传本项目为 <b>zhengchen-cam</b> 编译得到的 <code>build/xiaozhi.bin</code>。</p>
  <p class="warning">升级期间请保持供电和 Wi-Fi 稳定，不要关闭页面。成功后设备会自动重启。</p>
  <div id="meta" class="hint meta">正在读取设备信息……</div>
  <h2>运行诊断</h2>
  <div id="diag" class="diag">正在读取运行状态……</div>
  <button id="refreshDiag" type="button">手动刷新诊断</button>
  <label for="firmware">应用固件</label>
  <input id="firmware" type="file" accept=".bin,application/octet-stream">
  <button id="upload">上传并升级</button>
  <progress id="progress" max="100" value="0" hidden></progress>
  <div id="status" class="status"></div>
</main>
<script>
const $=id=>document.getElementById(id), button=$('upload'), status=$('status'), progress=$('progress');
let printerAddressEdited=false, printerSoundSchemeEdited=false;
$('printerAddress').oninput=()=>{printerAddressEdited=true;};
$('printerSoundScheme').onchange=()=>{printerSoundSchemeEdited=true;};
fetch('/api/info').then(r=>r.json()).then(i=>{$('meta').textContent=`当前版本：${i.version}\nOTA 验证标记：${i.build_label}\n设备地址：http://${location.host}/\n固件上限：${(i.max_size/1048576).toFixed(2)} MiB`;}).catch(()=>{$('meta').textContent='设备信息读取失败';});
function refreshDiag(){fetch('/api/diagnostics',{cache:'no-store'}).then(r=>r.json()).then(d=>{$('diag').textContent=`内部内存：空闲 ${(d.internal_free/1024).toFixed(1)} KiB，最大连续块 ${(d.internal_largest/1024).toFixed(1)} KiB\nPSRAM：空闲 ${(d.psram_free/1048576).toFixed(2)} MiB，最大连续块 ${(d.psram_largest/1048576).toFixed(2)} MiB\n启动后时间：${(d.uptime_ms/1000).toFixed(0)} 秒\n上次重启原因：${d.reset_reason}\n设备状态：${d.device_state}\n背光：${d.screen_auto_off?'已自动熄屏':'正常'} (${d.backlight_brightness}%)，${d.printer_job_active?'打印任务中常亮':'待机 '+d.screen_idle_seconds/60+' 分钟后熄屏'}`;}).catch(()=>{$('diag').textContent='运行诊断读取失败';});}
async function readPrinter(fill=false){
  try {
    const r=await fetch('/api/printer',{cache:'no-store'}), p=await r.json();
    if(!r.ok) throw Error(p.message||'读取失败');
    if(fill){
      $('printerAddress').value=p.address||'';
      printerAddressEdited=false;
      $('autoDiscovery').checked=p.auto_discovery;
      $('printerSound').checked=p.alerts_enabled;
      printerSoundSchemeEdited=false;
      $('printerKey').value='';
      $('printerKey').placeholder=p.api_key_set?'已保存，留空保留现有 Key':'局域网免认证可留空';
      $('clearKey').checked=false;
    }
    if(!printerSoundSchemeEdited)$('printerSoundScheme').value=p.sound_scheme;
    const lines=[p.configured?p.state:(p.auto_discovery?'自动搜索打印机':'监控已停用')];
    if(p.address) lines.push('当前地址：'+p.address);
    if(p.online){
      if(p.filename) lines.push('文件：'+p.filename);
      if(p.progress_percent!=null) lines.push('进度：'+p.progress_percent+'%');
      if(p.elapsed_seconds!=null) lines.push('已打印：'+Math.round(p.elapsed_seconds/60)+' 分钟');
      if(p.estimated_remaining_seconds!=null) lines.push('预计剩余：约 '+Math.round(p.estimated_remaining_seconds/60)+' 分钟');
      if(p.current_layer!=null&&p.total_layers!=null) lines.push('层数：'+p.current_layer+'/'+p.total_layers);
      for(const [name,t] of Object.entries(p.temperatures||{})){
        const label=name==='heater_bed'?'热床':name==='extruder'?'喷头 T0':'喷头 T'+name.slice(8);
        if(t.current_c!=null)lines.push(label+'：'+t.current_c.toFixed(1)+' °C'+(t.target_c!=null?' / 目标 '+t.target_c+' °C':''));
      }
    }
    if(p.message)lines.push(p.message);
    if(p.last_update_seconds_ago!=null)lines.push('上次有效状态：'+Math.round(p.last_update_seconds_ago)+' 秒前');
    lines.push('提示音：'+(p.alerts_enabled?'开启':'关闭')+'，'+(p.sound_scheme==='bambu'?'拓竹':'原创')+'方案');
    $('printerStatus').textContent=lines.join('\n');
  } catch(e) { $('printerStatus').textContent='打印机状态读取失败'; }
}
async function printerPost(path,body){
  const password=$('password').value;
  if(!password)throw Error('请输入管理口令');
  const r=await fetch(path,{method:'POST',headers:{'X-OTA-Password':password,'Content-Type':'application/json'},body:body===undefined?undefined:JSON.stringify(body)});
  const d=await r.json();
  if(!r.ok)throw Error(d.message||'操作失败');
  return d;
}
$('savePrinter').onclick=async()=>{
  $('savePrinter').disabled=true;
  try{
    const config={auto_discovery:$('autoDiscovery').checked,alerts_enabled:$('printerSound').checked};
    if(printerAddressEdited)config.address=$('printerAddress').value;
    if(printerSoundSchemeEdited)config.sound_scheme=$('printerSoundScheme').value;
    if($('clearKey').checked)config.api_key='';
    else if($('printerKey').value)config.api_key=$('printerKey').value;
    const d=await printerPost('/api/printer',config);
    $('printerFeedback').textContent=d.message;
    await readPrinter(true);
  }catch(e){$('printerFeedback').textContent=e.message;}
  finally{$('savePrinter').disabled=false;}
};
$('refreshPrinter').onclick=()=>readPrinter();
$('testPrinter').onclick=async()=>{
  try{const d=await printerPost('/api/printer/test');$('printerFeedback').textContent=d.message;}
  catch(e){$('printerFeedback').textContent=e.message;}
};
readPrinter(true);
$('refreshDiag').onclick=refreshDiag;refreshDiag();
button.onclick=()=>{
  const file=$('firmware').files[0], password=$('password').value;
  if(!password){status.textContent='请输入 OTA 口令。';return}
  if(!file){status.textContent='请选择 xiaozhi.bin。';return}
  if(file.name!=='xiaozhi.bin'&&!confirm(`选择的文件是 ${file.name}，不是 xiaozhi.bin。仍要继续吗？`))return;
  if(!confirm('确定开始升级？上传和写入期间不能断电。'))return;
  button.disabled=true;progress.hidden=false;progress.value=0;status.textContent='正在上传固件……';
  const xhr=new XMLHttpRequest();xhr.open('POST','/api/update');xhr.setRequestHeader('X-OTA-Password',password);xhr.setRequestHeader('Content-Type','application/octet-stream');
  xhr.upload.onprogress=e=>{if(e.lengthComputable){progress.value=e.loaded*100/e.total;status.textContent=`正在上传：${progress.value.toFixed(1)}%`;}};
  xhr.onload=()=>{let msg=xhr.responseText;try{msg=JSON.parse(msg).message||msg}catch(e){}status.textContent=xhr.status===200?`${msg}\n设备正在重启，请等待约 15 秒后刷新页面。`:`升级失败：${msg}`;if(xhr.status!==200)button.disabled=false;};
  xhr.onerror=()=>{status.textContent='连接中断。若设备没有自动重启，请重新打开页面确认状态。';button.disabled=false;};xhr.send(file);
};
</script></body></html>)HTML";

bool ConstantTimeEquals(const char* lhs, const char* rhs) {
    const size_t lhs_len = strlen(lhs);
    const size_t rhs_len = strlen(rhs);
    size_t difference = lhs_len ^ rhs_len;
    const size_t compare_len = std::max(lhs_len, rhs_len);
    for (size_t i = 0; i < compare_len; ++i) {
        const unsigned char left = i < lhs_len ? static_cast<unsigned char>(lhs[i]) : 0;
        const unsigned char right = i < rhs_len ? static_cast<unsigned char>(rhs[i]) : 0;
        difference |= left ^ right;
    }
    return difference == 0;
}

void RestoreAfterFailure() {
    auto& app = Application::GetInstance();
    app.GetAudioService().Start();
    Board::GetInstance().SetPowerSaveLevel(PowerSaveLevel::LOW_POWER);
    app.SetDeviceState(kDeviceStateIdle);
}

}  // namespace

OtaWebServer::~OtaWebServer() {
    Stop();
}

bool OtaWebServer::Start() {
    if (server_ != nullptr) {
        return true;
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = OTA_WEB_PORT;
    config.max_uri_handlers = 7;
    config.stack_size = 8192;
    config.recv_wait_timeout = 15;
    config.send_wait_timeout = 15;
    config.lru_purge_enable = true;

    esp_err_t err = httpd_start(&server_, &config);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Failed to start OTA web server: %s", esp_err_to_name(err));
        server_ = nullptr;
        return false;
    }

    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = HandleIndex, .user_ctx = this},
        {.uri = "/api/info", .method = HTTP_GET, .handler = HandleInfo, .user_ctx = this},
        {.uri = "/api/diagnostics", .method = HTTP_GET, .handler = HandleDiagnostics, .user_ctx = this},
        {.uri = "/api/printer", .method = HTTP_GET, .handler = HandlePrinterInfo, .user_ctx = this},
        {.uri = "/api/printer", .method = HTTP_POST, .handler = HandlePrinterConfig, .user_ctx = this},
        {.uri = "/api/printer/test", .method = HTTP_POST, .handler = HandlePrinterTest, .user_ctx = this},
        {.uri = "/api/update", .method = HTTP_POST, .handler = HandleUpdate, .user_ctx = this},
    };
    for (const auto& route : routes) {
        err = httpd_register_uri_handler(server_, &route);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "Failed to register %s: %s", route.uri, esp_err_to_name(err));
            Stop();
            return false;
        }
    }

    const std::string ip = WifiManager::GetInstance().GetIpAddress();
    ESP_LOGI(kTag, "OTA page ready: http://%s:%d/", ip.c_str(), OTA_WEB_PORT);
    return true;
}

void OtaWebServer::Stop() {
    if (server_ != nullptr) {
        httpd_stop(server_);
        server_ = nullptr;
        ESP_LOGI(kTag, "OTA web server stopped");
    }
}

esp_err_t OtaWebServer::HandleIndex(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, kIndexHtml, HTTPD_RESP_USE_STRLEN);
}

esp_err_t OtaWebServer::HandleInfo(httpd_req_t* req) {
    const esp_partition_t* partition = esp_ota_get_next_update_partition(nullptr);
    const esp_app_desc_t* app = esp_app_get_description();
    char json[256];
    snprintf(json, sizeof(json),
             "{\"version\":\"%s\",\"project\":\"%s\",\"build_label\":\"%s\",\"max_size\":%lu,\"updating\":%s}",
             app->version, app->project_name, OTA_WEB_BUILD_LABEL,
             partition == nullptr ? 0UL : static_cast<unsigned long>(partition->size),
             static_cast<OtaWebServer*>(req->user_ctx)->update_in_progress_.load() ? "true" : "false");
    return SendJson(req, "200 OK", json);
}

esp_err_t OtaWebServer::HandleDiagnostics(httpd_req_t* req) {
    const char* reset_reason = "unknown";
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON: reset_reason = "power_on"; break;
        case ESP_RST_SW: reset_reason = "software_restart"; break;
        case ESP_RST_PANIC: reset_reason = "panic"; break;
        case ESP_RST_INT_WDT: reset_reason = "interrupt_watchdog"; break;
        case ESP_RST_TASK_WDT: reset_reason = "task_watchdog"; break;
        case ESP_RST_WDT: reset_reason = "watchdog"; break;
        case ESP_RST_BROWNOUT: reset_reason = "brownout"; break;
        default: break;
    }
    // Nano printf does not support every length modifier, including ll.
    // Use the same JSON serialization as the other device status APIs.
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_CreateObject(), cJSON_Delete);
    cJSON_AddNumberToObject(root.get(), "internal_free", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(root.get(), "internal_largest", heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(root.get(), "psram_free", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    cJSON_AddNumberToObject(root.get(), "psram_largest", heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    cJSON_AddNumberToObject(root.get(), "uptime_ms", esp_timer_get_time() / 1000);
    cJSON_AddStringToObject(root.get(), "reset_reason", reset_reason);
    cJSON_AddStringToObject(root.get(), "device_state",
        DeviceStateMachine::GetStateName(Application::GetInstance().GetDeviceState()));
    cJSON_AddBoolToObject(root.get(), "screen_auto_off", ScreenIdle::GetInstance().IsOff());
    cJSON_AddBoolToObject(root.get(), "printer_job_active", PrinterMonitor::GetInstance().HasActivePrint());
    cJSON_AddNumberToObject(root.get(), "screen_idle_seconds", ScreenIdle::kTimeoutSeconds);
    cJSON_AddNumberToObject(root.get(), "backlight_brightness", Board::GetInstance().GetBacklight()->brightness());
    const auto& audio = Application::GetInstance().GetAudioService();
    cJSON_AddBoolToObject(root.get(), "voice_processor_running", audio.IsAudioProcessorRunning());
    cJSON_AddBoolToObject(root.get(), "wake_word_running", audio.IsWakeWordRunning());
    char* json = cJSON_PrintUnformatted(root.get());
    if (!json) return SendJson(req, "500 Internal Server Error", "{\"message\":\"内存不足\"}");
    auto result = SendJson(req, "200 OK", json);
    cJSON_free(json);
    return result;
}

esp_err_t OtaWebServer::HandlePrinterInfo(httpd_req_t* req) {
    auto json = PrinterMonitor::GetInstance().StatusJson(true);
    if (json.empty()) {
        return SendJson(req, "500 Internal Server Error", "{\"message\":\"内存不足\"}");
    }
    return SendJson(req, "200 OK", json.c_str());
}

esp_err_t OtaWebServer::HandlePrinterConfig(httpd_req_t* req) {
    if (!Authenticate(req)) {
        return SendJson(req, "401 Unauthorized", "{\"message\":\"管理口令错误\"}");
    }
    if (req->content_len == 0 || req->content_len > 1024) {
        return SendJson(req, "400 Bad Request", "{\"message\":\"配置内容无效\"}");
    }
    std::string body(req->content_len, '\0');
    size_t offset = 0;
    while (offset < body.size()) {
        int received = httpd_req_recv(req, body.data() + offset, body.size() - offset);
        if (received <= 0) return ESP_FAIL;
        offset += received;
    }
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_ParseWithLength(body.data(), body.size()), cJSON_Delete);
    auto address = cJSON_GetObjectItemCaseSensitive(root.get(), "address");
    auto key = cJSON_GetObjectItemCaseSensitive(root.get(), "api_key");
    auto alerts = cJSON_GetObjectItemCaseSensitive(root.get(), "alerts_enabled");
    auto automatic = cJSON_GetObjectItemCaseSensitive(root.get(), "auto_discovery");
    auto scheme = cJSON_GetObjectItemCaseSensitive(root.get(), "sound_scheme");
    if ((address && !cJSON_IsString(address)) || !cJSON_IsBool(alerts) ||
        (key && !cJSON_IsString(key)) || (automatic && !cJSON_IsBool(automatic))) {
        return SendJson(req, "400 Bad Request", "{\"message\":\"配置参数无效\"}");
    }
    std::optional<std::string> api_key;
    if (key) api_key = key->valuestring;
    std::optional<std::string> printer_address;
    if (address) printer_address = address->valuestring;
    std::optional<bool> auto_discovery;
    if (automatic) auto_discovery = cJSON_IsTrue(automatic);
    std::optional<PrinterSoundScheme> sound_scheme;
    if (scheme) {
        if (cJSON_IsString(scheme)) {
            sound_scheme = ParsePrinterSoundScheme(scheme->valuestring);
        }
        if (!sound_scheme) {
            return SendJson(req, "400 Bad Request", "{\"message\":\"提示音方案只能选择原创或拓竹\"}");
        }
    }
    std::string error;
    if (!PrinterMonitor::GetInstance().Configure(printer_address, api_key, cJSON_IsTrue(alerts), auto_discovery, error,
                                                sound_scheme)) {
        std::unique_ptr<cJSON, decltype(&cJSON_Delete)> response(cJSON_CreateObject(), cJSON_Delete);
        cJSON_AddStringToObject(response.get(), "message", error.c_str());
        char* json = cJSON_PrintUnformatted(response.get());
        auto result = SendJson(req, "400 Bad Request", json ? json : "{}");
        cJSON_free(json);
        return result;
    }
    return SendJson(req, "200 OK", "{\"message\":\"配置已保存，状态将自动更新\"}");
}

esp_err_t OtaWebServer::HandlePrinterTest(httpd_req_t* req) {
    if (!Authenticate(req)) {
        return SendJson(req, "401 Unauthorized", "{\"message\":\"管理口令错误\"}");
    }
    if (!PrinterMonitor::GetInstance().PreviewSound(PrinterAlert::Completed)) {
        return SendJson(req, "409 Conflict", "{\"message\":\"请先开启提示音，或等待已有提示播放结束\"}");
    }
    return SendJson(req, "200 OK", "{\"message\":\"已加入试听队列，空闲时播放\"}");
}

bool OtaWebServer::Authenticate(httpd_req_t* req) {
    const size_t length = httpd_req_get_hdr_value_len(req, "X-OTA-Password");
    if (length == 0 || length > 63) {
        return false;
    }
    std::array<char, 64> supplied{};
    if (httpd_req_get_hdr_value_str(req, "X-OTA-Password", supplied.data(), supplied.size()) != ESP_OK) {
        return false;
    }
    return ConstantTimeEquals(supplied.data(), OTA_WEB_PASSWORD);
}

esp_err_t OtaWebServer::SendJson(httpd_req_t* req, const char* status, const char* json) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

esp_err_t OtaWebServer::HandleUpdate(httpd_req_t* req) {
    auto* self = static_cast<OtaWebServer*>(req->user_ctx);
    if (!Authenticate(req)) {
        return SendJson(req, "401 Unauthorized", "{\"message\":\"OTA 口令错误\"}");
    }

    bool expected = false;
    if (!self->update_in_progress_.compare_exchange_strong(expected, true)) {
        return SendJson(req, "409 Conflict", "{\"message\":\"已有升级正在进行\"}");
    }
    auto clear_in_progress = [self]() { self->update_in_progress_.store(false); };

    const esp_partition_t* partition = esp_ota_get_next_update_partition(nullptr);
    const size_t minimum_image_size = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t);
    if (partition == nullptr || req->content_len < minimum_image_size ||
        static_cast<size_t>(req->content_len) > partition->size) {
        clear_in_progress();
        return SendJson(req, "400 Bad Request", "{\"message\":\"固件为空、过大或 OTA 分区不可用\"}");
    }

    auto& app = Application::GetInstance();
    if (app.GetDeviceState() != kDeviceStateIdle || !app.SetDeviceState(kDeviceStateUpgrading)) {
        clear_in_progress();
        return SendJson(req, "409 Conflict", "{\"message\":\"设备正在对话或执行任务，请等待空闲后重试\"}");
    }

    Board::GetInstance().SetPowerSaveLevel(PowerSaveLevel::PERFORMANCE);
    app.GetAudioService().Stop();

    auto* buffer = static_cast<uint8_t*>(heap_caps_malloc(kReceiveBufferSize, MALLOC_CAP_INTERNAL));
    if (buffer == nullptr) {
        RestoreAfterFailure();
        clear_in_progress();
        return SendJson(req, "500 Internal Server Error", "{\"message\":\"内存不足\"}");
    }

    size_t buffered = 0;
    int consecutive_timeouts = 0;
    while (buffered < minimum_image_size) {
        const int received = httpd_req_recv(req, reinterpret_cast<char*>(buffer + buffered),
                                            kReceiveBufferSize - buffered);
        if (received == HTTPD_SOCK_ERR_TIMEOUT && consecutive_timeouts++ < kMaxConsecutiveTimeouts) {
            continue;
        }
        if (received <= 0) {
            heap_caps_free(buffer);
            RestoreAfterFailure();
            clear_in_progress();
            return ESP_FAIL;
        }
        buffered += received;
        consecutive_timeouts = 0;
    }

    const auto* image_header = reinterpret_cast<const esp_image_header_t*>(buffer);
    const auto* new_app = reinterpret_cast<const esp_app_desc_t*>(
        buffer + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t));
    const esp_app_desc_t* current_app = esp_app_get_description();
    if (image_header->magic != ESP_IMAGE_HEADER_MAGIC ||
        strncmp(new_app->project_name, current_app->project_name, sizeof(new_app->project_name)) != 0) {
        heap_caps_free(buffer);
        RestoreAfterFailure();
        clear_in_progress();
        return SendJson(req, "400 Bad Request", "{\"message\":\"不是兼容的小智应用固件\"}");
    }

    ESP_LOGI(kTag, "Uploading version %s (%d bytes) to %s", new_app->version,
             req->content_len, partition->label);
    esp_ota_handle_t update_handle = 0;
    esp_err_t err = esp_ota_begin(partition, req->content_len, &update_handle);
    if (err == ESP_OK) {
        err = esp_ota_write(update_handle, buffer, buffered);
    }

    size_t written = buffered;
    while (err == ESP_OK && written < static_cast<size_t>(req->content_len)) {
        const size_t remaining = static_cast<size_t>(req->content_len) - written;
        const int received = httpd_req_recv(req, reinterpret_cast<char*>(buffer),
                                            std::min(kReceiveBufferSize, remaining));
        if (received == HTTPD_SOCK_ERR_TIMEOUT && consecutive_timeouts++ < kMaxConsecutiveTimeouts) {
            continue;
        }
        if (received <= 0) {
            err = ESP_FAIL;
            break;
        }
        consecutive_timeouts = 0;
        err = esp_ota_write(update_handle, buffer, received);
        written += received;
    }
    heap_caps_free(buffer);

    if (err == ESP_OK && written == static_cast<size_t>(req->content_len)) {
        err = esp_ota_end(update_handle);
        update_handle = 0;
    }
    if (err == ESP_OK) {
        err = esp_ota_set_boot_partition(partition);
    }
    if (err != ESP_OK) {
        if (update_handle != 0) {
            esp_ota_abort(update_handle);
        }
        ESP_LOGE(kTag, "OTA upload failed after %u bytes: %s",
                 static_cast<unsigned>(written), esp_err_to_name(err));
        RestoreAfterFailure();
        clear_in_progress();
        return SendJson(req, "500 Internal Server Error", "{\"message\":\"固件接收、校验或写入失败\"}");
    }

    ESP_LOGI(kTag, "OTA upload complete; rebooting into %s", partition->label);
    SendJson(req, "200 OK", "{\"message\":\"升级成功\"}");
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
    return ESP_OK;
}
