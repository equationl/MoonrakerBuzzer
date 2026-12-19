#ifndef ZHENGCHEN_CAM_OTA_WEB_SERVER_H
#define ZHENGCHEN_CAM_OTA_WEB_SERVER_H

#include <atomic>

#include <esp_http_server.h>

class OtaWebServer {
public:
    OtaWebServer() = default;
    ~OtaWebServer();

    bool Start();
    void Stop();

private:
    static esp_err_t HandleIndex(httpd_req_t* req);
    static esp_err_t HandleInfo(httpd_req_t* req);
    static esp_err_t HandleDiagnostics(httpd_req_t* req);
    static esp_err_t HandlePrinterInfo(httpd_req_t* req);
    static esp_err_t HandlePrinterConfig(httpd_req_t* req);
    static esp_err_t HandlePrinterTest(httpd_req_t* req);
    static esp_err_t HandleUpdate(httpd_req_t* req);

    static bool Authenticate(httpd_req_t* req);
    static esp_err_t SendJson(httpd_req_t* req, const char* status, const char* json);

    httpd_handle_t server_ = nullptr;
    std::atomic<bool> update_in_progress_{false};
};

#endif  // ZHENGCHEN_CAM_OTA_WEB_SERVER_H
