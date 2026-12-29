// The Mosaico camera module (left slot only). Opened on demand, so its pins are free otherwise.
#include <inttypes.h>
#include <string.h>
#include "bsp/esp_mosaico.h"
#include "driver/jpeg_encode.h"
#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "g.h"
#include "mosaico_module_camera.h"

#define CROP 640
#define FB_BYTES (SCR * SCR * 2)
static const char *TAG = "camera";
static mosaico_camera_handle_t s_cam;
static ppa_client_handle_t s_ppa;
static jpeg_encoder_handle_t s_jpg;
static uint16_t *s_buf;
static SemaphoreHandle_t s_lock;
static volatile bool s_open;

static void lock(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

bool cam_is_open(void) { return s_open; }

static esp_err_t open_locked(void)
{
    esp_err_t e;
    if (!s_buf) s_buf = heap_caps_aligned_calloc(128, 1, FB_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA);
    if (!s_buf) return ESP_ERR_NO_MEM;
    if (!s_ppa) {
        ppa_client_config_t pc = {.oper_type = PPA_OPERATION_SRM, .max_pending_trans_num = 1};
        if ((e = ppa_register_client(&pc, &s_ppa)) != ESP_OK) return e;
    }
    mosaico_camera_config_t cfg = MOSAICO_CAMERA_DEFAULT_CONFIG();
    if ((e = mosaico_camera_new(&cfg, &s_cam)) != ESP_OK) return e;
    if ((e = mosaico_camera_open(s_cam)) == ESP_OK) e = mosaico_camera_start_stream(s_cam);
    if (e != ESP_OK) {
        mosaico_camera_del(s_cam);
        s_cam = NULL;
    }
    return e;
}

esp_err_t cam_open(void)
{
    lock();
    esp_err_t e = s_open ? ESP_OK : open_locked();
    s_open = e == ESP_OK;
    xSemaphoreGive(s_lock);
    if (e != ESP_OK) ESP_LOGW(TAG, "camera not opened: %s", esp_err_to_name(e));
    return e;
}

void cam_close(void)
{
    lock();
    if (s_cam) {
        mosaico_camera_stop_stream(s_cam);
        mosaico_camera_close(s_cam);
        mosaico_camera_del(s_cam);
        s_cam = NULL;
    }
    s_open = false;
    xSemaphoreGive(s_lock);
}

static esp_err_t grab_locked(void)
{
    if (!s_cam) return ESP_ERR_INVALID_STATE;
    mosaico_camera_frame_t f = {0};
    esp_err_t e = mosaico_camera_get_frame(s_cam, &f);
    if (e != ESP_OK) return e;
    uint32_t bpl = f.bytes_per_line ? f.bytes_per_line : f.width * 2;
    if (f.pixel_format != V4L2_PIX_FMT_UYVY || f.width < CROP || f.height < CROP || f.size < f.width * f.height * 2) {
        e = ESP_ERR_NOT_SUPPORTED;
    } else {
        esp_cache_msync((void *)f.data, f.size, ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
        esp_cache_msync(s_buf, FB_BYTES, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {
            .in = {.buffer = f.data, .pic_w = bpl / 2, .pic_h = f.height, .block_w = CROP, .block_h = CROP,
                   .block_offset_x = ((f.width - CROP) / 2) & ~1U, .block_offset_y = ((f.height - CROP) / 2) & ~1U,
                   .srm_cm = PPA_SRM_COLOR_MODE_YUV422_UYVY, .yuv_range = PPA_COLOR_RANGE_LIMIT,
                   .yuv_std = PPA_COLOR_CONV_STD_RGB_YUV_BT601},
            .out = {.buffer = s_buf, .buffer_size = FB_BYTES, .pic_w = SCR, .pic_h = SCR,
                    .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
            .rotation_angle = PPA_SRM_ROTATION_ANGLE_270,
            .scale_x = (float)SCR / CROP, .scale_y = (float)SCR / CROP, .mirror_y = true,
            .mode = PPA_TRANS_MODE_BLOCKING,
        };
        e = ppa_do_scale_rotate_mirror(s_ppa, &op);
        esp_cache_msync(s_buf, FB_BYTES, ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    }
    mosaico_camera_return_frame(s_cam, &f);
    return e;
}

esp_err_t cam_frame(uint16_t *out)
{
    lock();
    esp_err_t e = grab_locked();
    if (e == ESP_OK) memcpy(out, s_buf, FB_BYTES);
    xSemaphoreGive(s_lock);
    return e;
}

esp_err_t cam_jpeg(uint8_t **jpg, size_t *len)
{
    *jpg = NULL;
    esp_err_t e = ESP_FAIL;
    lock();
    for (int i = 0; i < 12; i++) e = grab_locked();      // let exposure settle
    if (e == ESP_OK && !s_jpg) {
        jpeg_encode_engine_cfg_t ec = {.timeout_ms = 500};
        e = jpeg_new_encoder_engine(&ec, &s_jpg);
    }
    if (e == ESP_OK) {
        jpeg_encode_memory_alloc_cfg_t mc = {.buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER};
        size_t cap = 0;
        uint8_t *o = jpeg_alloc_encoder_mem(200 * 1024, &mc, &cap);
        jpeg_encode_cfg_t jc = {.width = SCR, .height = SCR, .src_type = JPEG_ENCODE_IN_FORMAT_RGB565,
                                .sub_sample = JPEG_DOWN_SAMPLING_YUV420, .image_quality = 80};
        uint32_t n = 0;
        e = o ? jpeg_encoder_process(s_jpg, &jc, (uint8_t *)s_buf, FB_BYTES, o, cap, &n) : ESP_ERR_NO_MEM;
        if (e == ESP_OK) { *jpg = o; *len = n; } else heap_caps_free(o);
    }
    xSemaphoreGive(s_lock);
    return e;
}

const char *slots_describe(void)
{
    static char b[120];
    if (s_open) return "camera on in the left slot";
    mosaico_module_mgr_info_t l = {0}, r = {0};
    const char *s[2] = {"empty", "empty"};
    static char nm[2][33];
    mosaico_module_mgr_info_t *i[2] = {&l, &r};
    for (int k = 0; k < 2; k++) {
        if (mosaico_module_mgr_get_info(k, i[k]) != ESP_OK) { s[k] = "unknown"; continue; }
        if (i[k]->presence != MOSAICO_MODULE_PRESENCE_PRESENT) continue;
        s[k] = "unidentified module";
        if (i[k]->descriptor_state == MOSAICO_MODULE_DESCRIPTOR_VALID) {
            if (i[k]->eeprom.board_type == MOSAICO_BOARD_TYPE_CAMERA) s[k] = "camera (off)";
            else { memcpy(nm[k], i[k]->eeprom.board_name, 32); s[k] = nm[k]; }
        }
    }
    snprintf(b, sizeof(b), "left: %s, right: %s", s[0], s[1]);
    return b;
}

void slots_scan(bool on)
{
    if (on) mosaico_module_mgr_init(NULL);      // harmless when already running
    else if (!s_open) mosaico_module_mgr_deinit();
}
