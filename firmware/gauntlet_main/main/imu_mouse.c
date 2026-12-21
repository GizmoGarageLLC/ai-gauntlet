// QMI8658 air mouse (register-level driver on the BSP's shared I2C bus, address 0x6B).
#include <math.h>
#include <string.h>
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "imu_mouse.h"
#include "pc_link.h"

static const char *TAG = "imu_mouse";

// ---------------- tuning ----------------
// Which gyro axis drives which pointer axis depends on how the board sits in the jewel
// setting. Defaults assume the display faces up (chip Z = out of the back of the hand).
#define AIR_X_AXIS        2      // gyro axis for pointer X: 0 = X, 1 = Y, 2 = Z (yaw, hand turns left/right)
#define AIR_X_SIGN        (-1)
#define AIR_Y_AXIS        0      // gyro axis for pointer Y (pitch, wrist tilts up/down)
#define AIR_Y_SIGN        (-1)
#define AIR_GAIN          0.35f  // counts per degree at slow speed
#define AIR_ACCEL         0.012f // extra gain per dps (pointer acceleration)
#define AIR_DEADZONE_DPS  2.5f   // ignore tremor below this rate
#define AIR_PALM_UP_G     (-0.35f) // pause when the display faces down (palm up)

// ---------------- QMI8658 registers ----------------
#define QMI_ADDR      0x6B
#define REG_WHO_AM_I  0x00   // = 0x05
#define REG_CTRL1     0x02
#define REG_CTRL2     0x03   // accel: full scale + ODR
#define REG_CTRL3     0x04   // gyro:  full scale + ODR
#define REG_CTRL7     0x08   // sensor enable
#define REG_AX_L      0x35   // AX,AY,AZ,GX,GY,GZ little-endian int16
#define REG_RESET     0x60

#define ACC_LSB_PER_G     8192.0f   // +/-4 g
#define GYR_LSB_PER_DPS   64.0f     // +/-512 dps
#define RATE_HZ           100

static i2c_master_dev_handle_t s_dev;
static volatile bool s_enabled;
static volatile bool s_recal = true;
static bool s_ok;
static float s_bias[3];

static esp_err_t wr(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return i2c_master_transmit(s_dev, b, 2, 50);
}

static esp_err_t rd(uint8_t reg, uint8_t *buf, size_t n)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, buf, n, 50);
}

static bool read_sample(float acc_g[3], float gyr_dps[3])
{
    uint8_t b[12];
    if (rd(REG_AX_L, b, sizeof(b)) != ESP_OK) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        int16_t a = (int16_t)(b[2 * i] | (b[2 * i + 1] << 8));
        int16_t g = (int16_t)(b[6 + 2 * i] | (b[6 + 2 * i + 1] << 8));
        acc_g[i] = a / ACC_LSB_PER_G;
        gyr_dps[i] = g / GYR_LSB_PER_DPS;
    }
    return true;
}

static void calibrate(void)
{
    float sum[3] = {0};
    int n = 0;
    for (int i = 0; i < RATE_HZ; i++) {   // ~1 s
        float a[3], g[3];
        if (read_sample(a, g)) {
            for (int k = 0; k < 3; k++) sum[k] += g[k];
            n++;
        }
        vTaskDelay(pdMS_TO_TICKS(1000 / RATE_HZ));
    }
    if (n > 0) {
        for (int k = 0; k < 3; k++) s_bias[k] = sum[k] / n;
    }
    ESP_LOGI(TAG, "gyro bias %.2f %.2f %.2f dps", s_bias[0], s_bias[1], s_bias[2]);
}

static float shape(float dps)
{
    float m = fabsf(dps);
    if (m < AIR_DEADZONE_DPS) {
        return 0.f;
    }
    float v = (m - AIR_DEADZONE_DPS) * (AIR_GAIN + AIR_ACCEL * m);
    return copysignf(v, dps);
}

static int8_t take(float *acc)
{
    float v = *acc;
    if (v > 127.f) v = 127.f;
    if (v < -127.f) v = -127.f;
    int8_t out = (int8_t)v;
    *acc -= out;
    return out;
}

static void imu_task(void *arg)
{
    float ax = 0, ay = 0;
    int still = 0;
    const TickType_t period = pdMS_TO_TICKS(1000 / RATE_HZ);
    TickType_t wake = xTaskGetTickCount();
    while (true) {
        vTaskDelayUntil(&wake, period);
        if (s_recal) {
            s_recal = false;
            calibrate();
            wake = xTaskGetTickCount();
            continue;
        }
        float a[3], g[3];
        if (!read_sample(a, g)) {
            continue;
        }
        for (int k = 0; k < 3; k++) g[k] -= s_bias[k];

        // slow bias tracking while the hand is still (gyro drifts with temperature)
        bool quiet = fabsf(g[0]) < 1.5f && fabsf(g[1]) < 1.5f && fabsf(g[2]) < 1.5f;
        still = quiet ? still + 1 : 0;
        if (still > RATE_HZ) {
            for (int k = 0; k < 3; k++) s_bias[k] += 0.01f * g[k];
        }

        if (!s_enabled || !pc_link_connected() || a[2] < AIR_PALM_UP_G) {
            ax = ay = 0;
            continue;
        }
        ax += AIR_X_SIGN * shape(g[AIR_X_AXIS]) / RATE_HZ * 10.f;
        ay += AIR_Y_SIGN * shape(g[AIR_Y_AXIS]) / RATE_HZ * 10.f;
        int8_t dx = take(&ax), dy = take(&ay);
        if (dx || dy) {
            pc_link_mouse(0, dx, dy, 0);
        }
    }
}

esp_err_t imu_mouse_start(void)
{
    bsp_i2c_init();   // no-op if the BSP already brought the bus up
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    if (!bus) {
        ESP_LOGE(TAG, "no I2C bus");
        return ESP_FAIL;
    }
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = QMI_ADDR,
        .scl_speed_hz = 400000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &cfg, &s_dev));
    uint8_t id = 0;
    if (rd(REG_WHO_AM_I, &id, 1) != ESP_OK || id != 0x05) {
        ESP_LOGE(TAG, "QMI8658 not found (id 0x%02x)", id);
        return ESP_ERR_NOT_FOUND;
    }
    wr(REG_RESET, 0xB0);
    vTaskDelay(pdMS_TO_TICKS(20));
    wr(REG_CTRL1, 0x40);   // register auto-increment, little endian
    wr(REG_CTRL2, 0x16);   // accel +/-4 g, 125 Hz
    wr(REG_CTRL3, 0x56);   // gyro +/-512 dps, 125 Hz
    wr(REG_CTRL7, 0x03);   // enable accel + gyro
    vTaskDelay(pdMS_TO_TICKS(50));
    s_ok = true;
    xTaskCreatePinnedToCore(imu_task, "imu_mouse", 4096, NULL, 4, NULL, 1);
    ESP_LOGI(TAG, "air mouse ready");
    return ESP_OK;
}

bool imu_mouse_available(void)
{
    return s_ok;
}

void imu_mouse_enable(bool on)
{
    s_enabled = on && s_ok;
}

bool imu_mouse_enabled(void)
{
    return s_enabled;
}

void imu_mouse_recalibrate(void)
{
    s_recal = true;
}
