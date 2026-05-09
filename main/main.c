#include <stdio.h>

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/portmacro.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"

#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"

#include "esp_heap_caps.h"

#include "esp_camera.h"

#include "sdcard_storage.h"
#include "xiaozhi_ai_bridge.h"

// ESP32-S3-EYE (official pinout): OV2640 + ST7789 (240x240)
// If you are using a third-party clone, please double-check the pin mapping.

#define LCD_HOST                (SPI3_HOST)
#define LCD_H_RES               (240)
#define LCD_V_RES               (240)

#define LCD_PIN_SCLK            (GPIO_NUM_21) // BSP_LCD_PCLK
#define LCD_PIN_MOSI            (GPIO_NUM_47) // BSP_LCD_DATA0
#define LCD_PIN_CS              (GPIO_NUM_44)
#define LCD_PIN_DC              (GPIO_NUM_43)
#define LCD_PIN_RST             (-1)
#define LCD_PIN_BACKLIGHT       (GPIO_NUM_48)
#define LCD_BACKLIGHT_ON_LEVEL  (0) // active-low on ESP32-S3-EYE

#define CAM_PIN_PWDN            (-1)
#define CAM_PIN_RESET           (-1)
#define CAM_PIN_XCLK            (15)
#define CAM_PIN_SIOD            (4)
#define CAM_PIN_SIOC            (5)

#define CAM_PIN_D0              (11)
#define CAM_PIN_D1              (9)
#define CAM_PIN_D2              (8)
#define CAM_PIN_D3              (10)
#define CAM_PIN_D4              (12)
#define CAM_PIN_D5              (18)
#define CAM_PIN_D6              (17)
#define CAM_PIN_D7              (16)
#define CAM_PIN_VSYNC           (6)
#define CAM_PIN_HREF            (7)
#define CAM_PIN_PCLK            (13)

static const char *TAG = "cam_lcd";

static esp_lcd_panel_handle_t s_lcd_panel = NULL;
static esp_lcd_panel_io_handle_t s_lcd_io = NULL;
static SemaphoreHandle_t s_lcd_flush_sem = NULL;

static SemaphoreHandle_t s_camera_mutex = NULL;

typedef enum {
	APP_CMD_CAPTURE_TONGUE_COATING = 1,
} app_cmd_t;

static QueueHandle_t s_app_cmd_queue = NULL;

static bool xiaozhi_text_is_capture_request(const char *text)
{
	return text != NULL && strstr(text, "采集舌苔信息") != NULL;
}

void xiaozhi_ai_on_text(const char *text)
{
	if (!xiaozhi_text_is_capture_request(text)) {
		return;
	}
	if (s_app_cmd_queue == NULL) {
		ESP_LOGW(TAG, "cmd queue not ready");
		return;
	}

	const app_cmd_t cmd = APP_CMD_CAPTURE_TONGUE_COATING;
	BaseType_t ok = pdFALSE;

	if (xPortInIsrContext()) {
		BaseType_t high_task_woken = pdFALSE;
		ok = xQueueSendFromISR(s_app_cmd_queue, &cmd, &high_task_woken);
		if (high_task_woken) {
			portYIELD_FROM_ISR();
		}
	} else {
		ok = xQueueSend(s_app_cmd_queue, &cmd, 0);
	}

	if (ok != pdTRUE) {
		ESP_LOGW(TAG, "cmd queue full, drop capture request");
	}
}

static void camera_apply_sensor_defaults(void)
{
	sensor_t *s = esp_camera_sensor_get();
	if (s) {
		// Match ESP32-S3-EYE BSP defaults: vflip=1, hmirror=0
		s->set_vflip(s, 1);
		s->set_hmirror(s, 0);
	}
}

static bool lcd_color_trans_done_cb(esp_lcd_panel_io_handle_t panel_io,
									esp_lcd_panel_io_event_data_t *edata,
									void *user_ctx)
{
	(void)panel_io;
	(void)edata;
	BaseType_t high_task_woken = pdFALSE;
	SemaphoreHandle_t sem = (SemaphoreHandle_t)user_ctx;
	if (sem) {
		xSemaphoreGiveFromISR(sem, &high_task_woken);
	}
	return high_task_woken == pdTRUE;
}

static esp_err_t lcd_init(void)
{
	esp_err_t ret;

	// Backlight GPIO (active-low)
	gpio_config_t bk_gpio_cfg = {
		.pin_bit_mask = 1ULL << LCD_PIN_BACKLIGHT,
		.mode = GPIO_MODE_OUTPUT,
		.pull_up_en = GPIO_PULLUP_DISABLE,
		.pull_down_en = GPIO_PULLDOWN_DISABLE,
		.intr_type = GPIO_INTR_DISABLE,
	};
	ret = gpio_config(&bk_gpio_cfg);
	if (ret != ESP_OK) {
		ESP_LOGE(TAG, "backlight gpio_config failed: 0x%x", ret);
		return ret;
	}
	gpio_set_level(LCD_PIN_BACKLIGHT, !LCD_BACKLIGHT_ON_LEVEL);

	// SPI bus
	const spi_bus_config_t buscfg = {
		.sclk_io_num = LCD_PIN_SCLK,
		.mosi_io_num = LCD_PIN_MOSI,
		.miso_io_num = GPIO_NUM_NC,
		.quadwp_io_num = GPIO_NUM_NC,
		.quadhd_io_num = GPIO_NUM_NC,
		.max_transfer_sz = (LCD_H_RES * LCD_V_RES * 2) + 8,
	};
	ret = spi_bus_initialize(LCD_HOST, &buscfg, SPI_DMA_CH_AUTO);
	if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
		ESP_LOGE(TAG, "spi_bus_initialize failed: 0x%x", ret);
		return ret;
	}

	s_lcd_flush_sem = xSemaphoreCreateBinary();
	if (s_lcd_flush_sem == NULL) {
		ESP_LOGE(TAG, "failed to create lcd flush semaphore");
		return ESP_ERR_NO_MEM;
	}

	const esp_lcd_panel_io_spi_config_t io_config = {
		.dc_gpio_num = LCD_PIN_DC,
		.cs_gpio_num = LCD_PIN_CS,
		.spi_mode = 0,
		.pclk_hz = 80 * 1000 * 1000,
		.trans_queue_depth = 2,
		.on_color_trans_done = lcd_color_trans_done_cb,
		.user_ctx = (void *)s_lcd_flush_sem,
		.lcd_cmd_bits = 8,
		.lcd_param_bits = 8,
	};
	ret = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_config, &s_lcd_io);
	if (ret != ESP_OK) {
		ESP_LOGE(TAG, "esp_lcd_new_panel_io_spi failed: 0x%x", ret);
		return ret;
	}

	const esp_lcd_panel_dev_config_t panel_config = {
		.reset_gpio_num = LCD_PIN_RST,
		.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
		.data_endian = LCD_RGB_DATA_ENDIAN_BIG,
		.bits_per_pixel = 16,
		.flags = {
			.reset_active_high = 0,
		},
		.vendor_config = NULL,
	};
	ret = esp_lcd_new_panel_st7789(s_lcd_io, &panel_config, &s_lcd_panel);
	if (ret != ESP_OK) {
		ESP_LOGE(TAG, "esp_lcd_new_panel_st7789 failed: 0x%x", ret);
		return ret;
	}

	ret = esp_lcd_panel_reset(s_lcd_panel);
	if (ret != ESP_OK) {
		ESP_LOGE(TAG, "lcd reset failed: 0x%x", ret);
		return ret;
	}
	ret = esp_lcd_panel_init(s_lcd_panel);
	if (ret != ESP_OK) {
		ESP_LOGE(TAG, "lcd init failed: 0x%x", ret);
		return ret;
	}
	(void)esp_lcd_panel_invert_color(s_lcd_panel, true);
	(void)esp_lcd_panel_swap_xy(s_lcd_panel, false);
	(void)esp_lcd_panel_mirror(s_lcd_panel, false, false);

	ret = esp_lcd_panel_disp_on_off(s_lcd_panel, true);
	if (ret != ESP_OK) {
		ESP_LOGE(TAG, "lcd disp_on failed: 0x%x", ret);
		return ret;
	}

	gpio_set_level(LCD_PIN_BACKLIGHT, LCD_BACKLIGHT_ON_LEVEL);
	ESP_LOGI(TAG, "LCD ready (%dx%d)", LCD_H_RES, LCD_V_RES);
	return ESP_OK;
}

static esp_err_t camera_init(void)
{
	const camera_config_t camera_config = {
		.pin_pwdn = CAM_PIN_PWDN,
		.pin_reset = CAM_PIN_RESET,
		.pin_xclk = CAM_PIN_XCLK,
		.pin_sccb_sda = CAM_PIN_SIOD,
		.pin_sccb_scl = CAM_PIN_SIOC,

		.pin_d7 = CAM_PIN_D7,
		.pin_d6 = CAM_PIN_D6,
		.pin_d5 = CAM_PIN_D5,
		.pin_d4 = CAM_PIN_D4,
		.pin_d3 = CAM_PIN_D3,
		.pin_d2 = CAM_PIN_D2,
		.pin_d1 = CAM_PIN_D1,
		.pin_d0 = CAM_PIN_D0,
		.pin_vsync = CAM_PIN_VSYNC,
		.pin_href = CAM_PIN_HREF,
		.pin_pclk = CAM_PIN_PCLK,

		.xclk_freq_hz = 16 * 1000 * 1000,
		.ledc_timer = LEDC_TIMER_0,
		.ledc_channel = LEDC_CHANNEL_0,

		.pixel_format = PIXFORMAT_RGB565,
		.frame_size = FRAMESIZE_240X240,
		.jpeg_quality = 12,
		.fb_count = 2,
		.fb_location = CAMERA_FB_IN_PSRAM,
		.grab_mode = CAMERA_GRAB_LATEST,
	};

	esp_err_t err = esp_camera_init(&camera_config);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "esp_camera_init failed: 0x%x", err);
		return err;
	}

	camera_apply_sensor_defaults();

	ESP_LOGI(TAG, "Camera ready (RGB565 %dx%d)", LCD_H_RES, LCD_V_RES);
	return ESP_OK;
}

static esp_err_t camera_init_capture_jpeg(void)
{
	const camera_config_t camera_config = {
		.pin_pwdn = CAM_PIN_PWDN,
		.pin_reset = CAM_PIN_RESET,
		.pin_xclk = CAM_PIN_XCLK,
		.pin_sccb_sda = CAM_PIN_SIOD,
		.pin_sccb_scl = CAM_PIN_SIOC,

		.pin_d7 = CAM_PIN_D7,
		.pin_d6 = CAM_PIN_D6,
		.pin_d5 = CAM_PIN_D5,
		.pin_d4 = CAM_PIN_D4,
		.pin_d3 = CAM_PIN_D3,
		.pin_d2 = CAM_PIN_D2,
		.pin_d1 = CAM_PIN_D1,
		.pin_d0 = CAM_PIN_D0,
		.pin_vsync = CAM_PIN_VSYNC,
		.pin_href = CAM_PIN_HREF,
		.pin_pclk = CAM_PIN_PCLK,

		.xclk_freq_hz = 16 * 1000 * 1000,
		.ledc_timer = LEDC_TIMER_0,
		.ledc_channel = LEDC_CHANNEL_0,

		.pixel_format = PIXFORMAT_JPEG,
		.frame_size = FRAMESIZE_240X240,
		.jpeg_quality = 12,
		.fb_count = 1,
		.fb_location = CAMERA_FB_IN_PSRAM,
		.grab_mode = CAMERA_GRAB_LATEST,
	};

	esp_err_t err = esp_camera_init(&camera_config);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "esp_camera_init (jpeg) failed: 0x%x", err);
		return err;
	}

	camera_apply_sensor_defaults();
	ESP_LOGI(TAG, "Camera ready (JPEG %dx%d)", LCD_H_RES, LCD_V_RES);
	return ESP_OK;
}

static esp_err_t capture_and_save_tongue_image(void)
{
	esp_err_t err = ESP_OK;
	uint8_t *jpeg_copy = NULL;
	size_t jpeg_len = 0;

	if (s_camera_mutex == NULL) {
		return ESP_ERR_INVALID_STATE;
	}

	xSemaphoreTake(s_camera_mutex, portMAX_DELAY);

	// Switch camera from preview(RGB565) -> capture(JPEG)
	(void)esp_camera_deinit();
	err = camera_init_capture_jpeg();
	if (err != ESP_OK) {
		goto restore_preview;
	}

	camera_fb_t *fb = esp_camera_fb_get();
	if (fb == NULL) {
		ESP_LOGE(TAG, "esp_camera_fb_get (jpeg) returned NULL");
		err = ESP_FAIL;
		goto restore_preview;
	}

	if (fb->format != PIXFORMAT_JPEG) {
		ESP_LOGW(TAG, "unexpected capture format: %d", fb->format);
	}

	jpeg_len = fb->len;
	jpeg_copy = heap_caps_malloc(jpeg_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
	if (jpeg_copy == NULL) {
		ESP_LOGE(TAG, "malloc jpeg_copy failed: %u", (unsigned)jpeg_len);
		esp_camera_fb_return(fb);
		err = ESP_ERR_NO_MEM;
		goto restore_preview;
	}
	memcpy(jpeg_copy, fb->buf, jpeg_len);
	ESP_LOGI(TAG, "Captured JPEG: %u bytes", (unsigned)jpeg_len);
	
	esp_camera_fb_return(fb);

restore_preview:
	(void)esp_camera_deinit();
	esp_err_t preview_err = camera_init();
	if (preview_err != ESP_OK) {
		ESP_LOGE(TAG, "restore preview camera failed: 0x%x", preview_err);
		if (err == ESP_OK) {
			err = preview_err;
		}
	}

	xSemaphoreGive(s_camera_mutex);

	// Save after restoring preview, so the preview freezes as short as possible.
	if (jpeg_copy != NULL && jpeg_len > 0) {
		char saved_path[128] = {0};
		esp_err_t save_err = sdcard_storage_save_jpeg(jpeg_copy, jpeg_len, saved_path, sizeof(saved_path));
		if (save_err != ESP_OK) {
			ESP_LOGW(TAG, "sdcard_storage_save_jpeg failed: 0x%x", save_err);
			if (err == ESP_OK) {
				err = save_err;
			}
		}
		heap_caps_free(jpeg_copy);
	}

	return err;
}

static void app_cmd_task(void *arg)
{
	(void)arg;
	app_cmd_t cmd;
	while (1) {
		if (xQueueReceive(s_app_cmd_queue, &cmd, portMAX_DELAY) != pdTRUE) {
			continue;
		}

		switch (cmd) {
		case APP_CMD_CAPTURE_TONGUE_COATING:
			ESP_LOGI(TAG, "XiaoZhi command: capture tongue coating");
			(void)capture_and_save_tongue_image();
			break;
		default:
			ESP_LOGW(TAG, "unknown cmd: %d", (int)cmd);
			break;
		}
	}
}

static void camera_to_lcd_task(void *arg)
{
	(void)arg;
	const TickType_t flush_timeout = pdMS_TO_TICKS(1000);

	while (1) {
		xSemaphoreTake(s_camera_mutex, portMAX_DELAY);

		camera_fb_t *fb = esp_camera_fb_get();
		if (!fb) {
			ESP_LOGW(TAG, "esp_camera_fb_get returned NULL");
			xSemaphoreGive(s_camera_mutex);
			vTaskDelay(pdMS_TO_TICKS(10));
			continue;
		}

		if (fb->format != PIXFORMAT_RGB565 || fb->width != LCD_H_RES || fb->height != LCD_V_RES) {
			ESP_LOGW(TAG, "unexpected frame: fmt=%d w=%d h=%d", fb->format, fb->width, fb->height);
		} else {
			esp_lcd_panel_draw_bitmap(s_lcd_panel, 0, 0, LCD_H_RES, LCD_V_RES, fb->buf);
			// Wait for DMA transfer done before returning fb (buffer must stay valid)
			(void)xSemaphoreTake(s_lcd_flush_sem, flush_timeout);
		}

		esp_camera_fb_return(fb);
		xSemaphoreGive(s_camera_mutex);
	}
}

void app_main(void)
{
	ESP_LOGI(TAG, "Starting camera -> LCD preview");

	s_camera_mutex = xSemaphoreCreateMutex();
	ESP_ERROR_CHECK(s_camera_mutex != NULL ? ESP_OK : ESP_ERR_NO_MEM);

	s_app_cmd_queue = xQueueCreate(4, sizeof(app_cmd_t));
	ESP_ERROR_CHECK(s_app_cmd_queue != NULL ? ESP_OK : ESP_ERR_NO_MEM);

	ESP_ERROR_CHECK(lcd_init());
	ESP_ERROR_CHECK(camera_init());

	esp_err_t sd_err = sdcard_storage_init();
	if (sd_err != ESP_OK) {
		ESP_LOGW(TAG, "SD card mount failed (will retry on save): 0x%x", sd_err);
	}

	xTaskCreatePinnedToCore(app_cmd_task, "app_cmd", 4096, NULL, 6, NULL, 0);

	xTaskCreatePinnedToCore(camera_to_lcd_task, "camera_to_lcd", 4096, NULL, 5, NULL, 1);
}
