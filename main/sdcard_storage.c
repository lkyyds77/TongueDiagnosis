#include "sdcard_storage.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

static const char *TAG = "sdcard_storage";

#define SDCARD_MOUNT_POINT "/sdcard"

// ESP32-S3-EYE uSD card slot (SDMMC 1-bit mode) pin mapping.
// If you use a different board/revision, adjust these GPIOs.
#define SDCARD_SDMMC_CLK  (GPIO_NUM_39)
#define SDCARD_SDMMC_CMD  (GPIO_NUM_38)
#define SDCARD_SDMMC_D0   (GPIO_NUM_40)

static sdmmc_card_t *s_card = NULL;
static bool s_mounted = false;
static uint32_t s_file_seq = 0;

esp_err_t sdcard_storage_init(void)
{
    if (s_mounted) {
        return ESP_OK;
    }

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_1;

    sdmmc_slot_config_t slot_config = {
        .clk = SDCARD_SDMMC_CLK,
        .cmd = SDCARD_SDMMC_CMD,
        .d0 = SDCARD_SDMMC_D0,
        .d1 = GPIO_NUM_NC,
        .d2 = GPIO_NUM_NC,
        .d3 = GPIO_NUM_NC,
        .d4 = GPIO_NUM_NC,
        .d5 = GPIO_NUM_NC,
        .d6 = GPIO_NUM_NC,
        .d7 = GPIO_NUM_NC,
        .cd = SDMMC_SLOT_NO_CD,
        .wp = SDMMC_SLOT_NO_WP,
        .width = 1,
        .flags = 0,
    };

    const esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = 16 * 1024,
    };

    ESP_LOGI(TAG, "Mounting SD card at %s (SDMMC 1-bit)", SDCARD_MOUNT_POINT);
    esp_err_t err = esp_vfs_fat_sdmmc_mount(SDCARD_MOUNT_POINT, &host, &slot_config, &mount_config, &s_card);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_vfs_fat_sdmmc_mount failed: 0x%x (%s)", err, esp_err_to_name(err));
        return err;
    }

    s_mounted = true;
    sdmmc_card_print_info(stdout, s_card);
    return ESP_OK;
}

esp_err_t sdcard_storage_save_jpeg(const uint8_t *data, size_t len, char *out_path, size_t out_path_len)
{
    if (data == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = sdcard_storage_init();
    if (err != ESP_OK) {
        return err;
    }

    char path[128];

    // NOTE: FATFS long file names are disabled in this project (CONFIG_FATFS_LFN_NONE).
    // Use 8.3 short filenames: 8 chars + '.' + 3 chars.
    // Example: /sdcard/T0000001.JPG
    struct stat st;
    bool found = false;
    for (int i = 0; i < 100; i++) {
        const uint32_t seq = ++s_file_seq;
        snprintf(path, sizeof(path), SDCARD_MOUNT_POINT "/T%07u.JPG", (unsigned)(seq % 10000000));
        if (stat(path, &st) != 0) {
            found = true;
            break;
        }
    }
    if (!found) {
        ESP_LOGE(TAG, "failed to pick a unique filename");
        return ESP_FAIL;
    }

    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        ESP_LOGE(TAG, "fopen failed: errno=%d (%s)", errno, strerror(errno));
        return ESP_FAIL;
    }

    const size_t written = fwrite(data, 1, len, f);
    fflush(f);
    fclose(f);

    if (written != len) {
        ESP_LOGE(TAG, "short write: %u/%u", (unsigned)written, (unsigned)len);
        return ESP_FAIL;
    }

    if (out_path != NULL && out_path_len > 0) {
        snprintf(out_path, out_path_len, "%s", path);
    }

    ESP_LOGI(TAG, "Saved JPEG: %u bytes -> %s", (unsigned)len, path);
    return ESP_OK;
}
