#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Mount SD card (FAT) to VFS. Safe to call multiple times.
esp_err_t sdcard_storage_init(void);

// Save JPEG bytes to SD card. Returns ESP_OK and optionally outputs the saved path.
esp_err_t sdcard_storage_save_jpeg(const uint8_t *data, size_t len, char *out_path, size_t out_path_len);

#ifdef __cplusplus
}
#endif
