#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Upload an image buffer to cloud.
// This is intentionally a placeholder interface: implement your HTTP/MQTT/etc here.
// `content_type` examples: "image/jpeg", "application/octet-stream".
esp_err_t cloud_upload_image(const uint8_t *data, size_t len, const char *content_type);

#ifdef __cplusplus
}
#endif
