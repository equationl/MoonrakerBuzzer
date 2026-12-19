#include "sdkconfig.h"

#include <esp_heap_caps.h>
#include <cstdio>
#include <cstring>
#include <chrono>
#include <esp_log.h>
#include <img_converters.h>

#include "esp32_camera.h"
#include "board.h"
#include "display.h"
#include "lvgl_display.h"
#include "mcp_server.h"
#include "system_info.h"
#include "jpg/image_to_jpeg.h"
#include "esp_timer.h"
#include "http.h"

#if CONFIG_BOARD_TYPE_ZHENGCHEN_CAM
#include "boards/zhengchen-cam/printer_access_policy.h"
#endif

#define TAG "Esp32Camera"

Esp32Camera::Esp32Camera(const camera_config_t &config) {
    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_camera_init failed with error 0x%x", err);
        return;
    }

    sensor_t *s = esp_camera_sensor_get();
    if (s) {
        if (s->id.PID == GC0308_PID) {
            s->set_hmirror(s, 0); // Control camera mirror: 1 for mirror, 0 for normal
        }
        ESP_LOGI(TAG, "Camera initialized: format=%d", config.pixel_format);
    }

    streaming_on_ = true;
}

Esp32Camera::~Esp32Camera() {
    if (streaming_on_) {
        if (current_fb_) {
            esp_camera_fb_return(current_fb_);
            current_fb_ = nullptr;
        }
        if (encode_buf_) {
            heap_caps_free(encode_buf_);
            encode_buf_ = nullptr;
            encode_buf_size_ = 0;
        }
        esp_camera_deinit();
        streaming_on_ = false;
    }
}

void Esp32Camera::SetExplainUrl(const std::string &url, const std::string &token) {
    explain_url_ = url;
    explain_token_ = token;
}

bool Esp32Camera::Capture() {
    return CaptureInternal(true);
}

bool Esp32Camera::CaptureInternal(bool show_preview) {
    if (!streaming_on_) {
        return false;
    }

    // Get the latest frame, discard old frames for real-time performance
    for (int i = 0; i < 2; i++) {
        if (current_fb_) {
            esp_camera_fb_return(current_fb_);
        }
        current_fb_ = esp_camera_fb_get();
        if (!current_fb_) {
            ESP_LOGE(TAG, "Camera capture failed");
            return false;
        }
    }

    // Prepare encode buffer for RGB565 format (with optional byte swapping)
    if (current_fb_->format == PIXFORMAT_RGB565) {
        size_t pixel_count = current_fb_->width * current_fb_->height;
        size_t data_size = pixel_count * 2;

        // Allocate or reallocate encode buffer if needed
        if (encode_buf_size_ < data_size) {
            if (encode_buf_) {
                heap_caps_free(encode_buf_);
            }
            encode_buf_ = (uint8_t *)heap_caps_malloc(data_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (encode_buf_ == nullptr) {
                ESP_LOGE(TAG, "Failed to allocate memory for encode buffer");
                encode_buf_size_ = 0;
                return false;
            }
            encode_buf_size_ = data_size;
        }

        // Copy data to encode buffer with optional byte swapping
        uint16_t *src = (uint16_t *)current_fb_->buf;
        uint16_t *dst = (uint16_t *)encode_buf_;
        if (swap_bytes_enabled_) {
            for (size_t i = 0; i < pixel_count; i++) {
                dst[i] = __builtin_bswap16(src[i]);
            }
        } else {
            memcpy(encode_buf_, current_fb_->buf, data_size);
        }

        // Allocate separate buffer for preview display
        if (show_preview) {
            uint8_t *preview_data = (uint8_t *)heap_caps_malloc(data_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (preview_data != nullptr) {
                memcpy(preview_data, encode_buf_, data_size);
                auto display = dynamic_cast<LvglDisplay *>(Board::GetInstance().GetDisplay());
                if (display != nullptr) {
                    display->SetPreviewImage(std::make_unique<LvglAllocatedImage>(preview_data, data_size, current_fb_->width, current_fb_->height, current_fb_->width * 2, LV_COLOR_FORMAT_RGB565));
                } else {
                    heap_caps_free(preview_data);
                }
            }
        }
    } else if (current_fb_->format == PIXFORMAT_JPEG) {
        // JPEG format preview usually requires decoding, skip preview display for now, just log
        ESP_LOGW(TAG, "JPEG capture success, len=%zu, but not supported for preview", current_fb_->len);
    }

    ESP_LOGI(TAG, "Captured frame: %dx%d, len=%zu, format=%d",
             current_fb_->width, current_fb_->height, current_fb_->len, current_fb_->format);

    return true;
}

bool Esp32Camera::SetHMirror(bool enabled) {
    sensor_t *s = esp_camera_sensor_get();
    if (!s) {
        return false;
    }
    s->set_hmirror(s, enabled ? 1 : 0);
    return true;
}

bool Esp32Camera::SetVFlip(bool enabled) {
    sensor_t *s = esp_camera_sensor_get();
    if (!s) {
        return false;
    }
    s->set_vflip(s, enabled ? 1 : 0);
    return true;
}

bool Esp32Camera::SetSwapBytes(bool enabled) {
    swap_bytes_enabled_ = enabled;
    return true;
}

std::string Esp32Camera::Explain(const std::string &question) {
    return ExplainWithTimeout(question, 30000);
}

std::string Esp32Camera::CaptureAndExplain(const std::string &question) {
#if CONFIG_BOARD_TYPE_ZHENGCHEN_CAM
    // The cloud aborts synchronous MCP tools at about 10 seconds. Release the
    // camera before that deadline so a timed-out tool cannot poison later
    // photo requests.
    return CaptureAndExplainWithTimeout(question, 9000, true, 1000);
#else
    if (!Capture()) {
        throw std::runtime_error("Failed to capture photo");
    }
    return Explain(question);
#endif
}

std::string Esp32Camera::CaptureAndExplainWithTimeout(const std::string &question,
                                                       int timeout_ms,
                                                       bool show_preview,
                                                       int lock_timeout_ms) {
    std::unique_lock<std::timed_mutex> lock(operation_mutex_, std::defer_lock);
    if (!lock.try_lock_for(std::chrono::milliseconds(lock_timeout_ms))) {
        throw std::runtime_error("Camera is busy with another photo request");
    }
    if (!CaptureInternal(show_preview)) {
        throw std::runtime_error("Failed to capture photo");
    }
    return ExplainWithTimeout(question, timeout_ms);
}

std::string Esp32Camera::ExplainWithTimeout(const std::string &question, int timeout_ms) {
    if (explain_url_.empty()) {
        throw std::runtime_error("Image explain URL or token is not set");
    }
#if CONFIG_BOARD_TYPE_ZHENGCHEN_CAM
    if (!PrinterAccessPolicy::AllowsExternalUrl(explain_url_)) {
        throw std::runtime_error("Local network image explanation URL is blocked.");
    }
#endif

    if (current_fb_ == nullptr) {
        throw std::runtime_error("No camera frame captured");
    }

    const int64_t explain_deadline_us = esp_timer_get_time() +
        static_cast<int64_t>(timeout_ms) * 1000;

    // Encode synchronously into PSRAM. The previous implementation created a
    // new std::thread and a FreeRTOS queue for every photo. During rapid
    // repeated captures that fragmented scarce internal RAM, and an
    // encoder exit without a sentinel could leave the caller blocked forever.
    int64_t encode_start_us = esp_timer_get_time();
    v4l2_pix_fmt_t enc_fmt;
    switch (current_fb_->format) {
        case PIXFORMAT_RGB565:    enc_fmt = V4L2_PIX_FMT_RGB565; break;
        case PIXFORMAT_YUV422:    enc_fmt = V4L2_PIX_FMT_YUYV; break;
        case PIXFORMAT_YUV420:    enc_fmt = V4L2_PIX_FMT_YUV420; break;
        case PIXFORMAT_GRAYSCALE: enc_fmt = V4L2_PIX_FMT_GREY; break;
        case PIXFORMAT_JPEG:      enc_fmt = V4L2_PIX_FMT_JPEG; break;
        case PIXFORMAT_RGB888:    enc_fmt = V4L2_PIX_FMT_RGB24; break;
        default:
            ESP_LOGE(TAG, "Unsupported pixel format: %d", current_fb_->format);
            throw std::runtime_error("Unsupported camera pixel format");
    }

    uint8_t *jpeg_src_buf = current_fb_->buf;
    size_t jpeg_src_len = current_fb_->len;
    if (current_fb_->format == PIXFORMAT_RGB565 && encode_buf_ != nullptr) {
        jpeg_src_buf = encode_buf_;
        jpeg_src_len = encode_buf_size_;
    }

    JpegChunk jpeg_chunk = {.data = nullptr, .len = 0};
    bool encode_ok = image_to_jpeg_cb(
        jpeg_src_buf, jpeg_src_len, current_fb_->width, current_fb_->height,
        enc_fmt, 80,
        [](void* arg, size_t index, const void* data, size_t len) -> size_t {
            auto* chunk = static_cast<JpegChunk*>(arg);
            if (index != 0 || data == nullptr || len == 0) return len;
            chunk->data = static_cast<uint8_t*>(heap_caps_aligned_alloc(
                16, len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
            if (chunk->data != nullptr) {
                memcpy(chunk->data, data, len);
                chunk->len = len;
            }
            return len;
        }, &jpeg_chunk);
    if (!encode_ok || jpeg_chunk.data == nullptr || jpeg_chunk.len == 0) {
        ESP_LOGE(TAG, "JPEG encoder failed or produced empty output");
        if (jpeg_chunk.data != nullptr) heap_caps_free(jpeg_chunk.data);
        throw std::runtime_error("Failed to encode image to JPEG");
    }
    std::unique_ptr<uint8_t, void(*)(void*)> jpeg_guard(jpeg_chunk.data, heap_caps_free);
    ESP_LOGI(TAG, "JPEG encoding time: %ld ms",
             static_cast<long>((esp_timer_get_time() - encode_start_us) / 1000));

    auto network = Board::GetInstance().GetNetwork();
    auto http = network->CreateHttp(3);
    http->SetTimeout(timeout_ms);
    std::string boundary = "----ESP32_CAMERA_BOUNDARY";

    http->SetHeader("Device-Id", SystemInfo::GetMacAddress().c_str());
    http->SetHeader("Client-Id", Board::GetInstance().GetUuid().c_str());
    if (!explain_token_.empty()) {
        http->SetHeader("Authorization", "Bearer " + explain_token_);
    }
    http->SetHeader("Content-Type", "multipart/form-data; boundary=" + boundary);
    http->SetHeader("Transfer-Encoding", "chunked");
    if (!http->Open("POST", explain_url_)) {
        ESP_LOGE(TAG, "Failed to connect to explain URL");
        throw std::runtime_error("Failed to connect to explain URL");
    }

    {
        std::string question_field;
        question_field += "--" + boundary + "\r\n";
        question_field += "Content-Disposition: form-data; name=\"question\"\r\n";
        question_field += "\r\n";
        question_field += question + "\r\n";
        http->Write(question_field.c_str(), question_field.size());
    }
    {
        std::string file_header;
        file_header += "--" + boundary + "\r\n";
        file_header += "Content-Disposition: form-data; name=\"file\"; filename=\"camera.jpg\"\r\n";
        file_header += "Content-Type: image/jpeg\r\n";
        file_header += "\r\n";
        http->Write(file_header.c_str(), file_header.size());
    }

    const size_t total_sent = jpeg_chunk.len;
    if (http->Write(reinterpret_cast<const char*>(jpeg_chunk.data), jpeg_chunk.len) <= 0) {
        throw std::runtime_error("Failed to upload JPEG data");
    }

    {
        std::string multipart_footer;
        multipart_footer += "\r\n--" + boundary + "--\r\n";
        http->Write(multipart_footer.c_str(), multipart_footer.size());
    }
    http->Write("", 0);

    // GetStatusCode's timeout is per wait, not an overall request deadline.
    // Poll in short slices while enforcing one absolute request deadline;
    // the underlying client otherwise applies the timeout independently to
    // each wait and can retain the camera much longer than requested.
    int status_code = -1;
    while (true) {
        int64_t remaining_ms = (explain_deadline_us - esp_timer_get_time()) / 1000;
        if (remaining_ms <= 0) break;
        http->SetTimeout(static_cast<int>(remaining_ms > 1000 ? 1000 : remaining_ms));
        status_code = http->GetStatusCode();
        if (status_code >= 0) break;
    }
    if (status_code != 200) {
        ESP_LOGE(TAG, "Failed to upload photo, status code: %d", status_code);
        throw std::runtime_error("Failed to upload photo");
    }

    int64_t remaining_ms = (explain_deadline_us - esp_timer_get_time()) / 1000;
    if (remaining_ms <= 0) {
        throw std::runtime_error("Image explain timed out");
    }
    http->SetTimeout(static_cast<int>(remaining_ms));
    std::string result = http->ReadAll();
    if (result.empty() && esp_timer_get_time() >= explain_deadline_us) {
        throw std::runtime_error("Image explain timed out");
    }
    http->Close();

    size_t remain_stack_size = uxTaskGetStackHighWaterMark(nullptr);
    ESP_LOGI(TAG, "Explain image size=%dx%d, compressed size=%d, remain stack size=%d, question=%s\n%s",
             current_fb_->width, current_fb_->height, (int)total_sent, (int)remain_stack_size, question.c_str(), result.c_str());
    return result;
}
