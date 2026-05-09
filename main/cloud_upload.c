#include "cloud_upload.h"

#include "esp_log.h"

static const char *TAG = "cloud_upload";

esp_err_t cloud_upload_image(const uint8_t *data, size_t len, const char *content_type)
{
    if (data == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (content_type == NULL) {
        content_type = "application/octet-stream";
    }

    // TODO: Implement actual cloud upload (HTTP/MQTT/WebSocket, etc.).
    // For now we only log the intent and return NOT_SUPPORTED.
    ESP_LOGW(TAG, "Cloud upload not implemented; drop image: len=%u, content_type=%s",
             (unsigned)len, content_type);
    return ESP_ERR_NOT_SUPPORTED;
}
