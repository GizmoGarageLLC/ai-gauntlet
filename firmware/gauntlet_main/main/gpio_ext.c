// Push-to-talk button (GPIO16), status LED (GPIO17) and a spare pin (GPIO18)
// on the display board's 8-pin expansion header.
#include "app.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gpio_ext.h"

static const char *TAG = "gpio_ext";
static volatile led_mode_t s_led = LED_OFF;
static bool s_aux_is_output;

static void gpio_task(void *arg)
{
    bool pressed = false;
    int stable = 0;
    uint32_t tick = 0;
    while (true) {
        // --- button: 20 ms debounce, active low
        bool raw = gpio_get_level(GPIO_PTT_BUTTON) == 0;
        if (raw != pressed) {
            if (++stable >= 2) {
                pressed = raw;
                stable = 0;
                app_post(pressed ? EV_TALK_DOWN : EV_TALK_UP, 0);
            }
        } else {
            stable = 0;
        }
        // --- LED pattern
        int level = 0;
        switch (s_led) {
        case LED_ON: level = 1; break;
        case LED_BLINK_SLOW: level = (tick / 50) % 2; break;   // 1 Hz
        case LED_BLINK_FAST: level = (tick / 12) % 2; break;   // ~4 Hz
        default: level = 0; break;
        }
        gpio_set_level(GPIO_STATUS_LED, level);
        tick++;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

esp_err_t gpio_ext_start(void)
{
    gpio_config_t btn = {
        .pin_bit_mask = (1ULL << GPIO_PTT_BUTTON) | (1ULL << GPIO_AUX),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&btn));
    gpio_config_t led = {
        .pin_bit_mask = 1ULL << GPIO_STATUS_LED,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&led));
    gpio_set_level(GPIO_STATUS_LED, 0);
    xTaskCreatePinnedToCore(gpio_task, "gpio_ext", 3072, NULL, 4, NULL, 1);
    ESP_LOGI(TAG, "PTT on GPIO%d, LED on GPIO%d, AUX on GPIO%d", GPIO_PTT_BUTTON, GPIO_STATUS_LED, GPIO_AUX);
    return ESP_OK;
}

void gpio_ext_led(led_mode_t mode)
{
    s_led = mode;
}

void gpio_ext_aux_output(bool level)
{
    if (!s_aux_is_output) {
        gpio_set_direction(GPIO_AUX, GPIO_MODE_OUTPUT);
        s_aux_is_output = true;
    }
    gpio_set_level(GPIO_AUX, level);
}

bool gpio_ext_aux_read(void)
{
    if (s_aux_is_output) {
        gpio_set_direction(GPIO_AUX, GPIO_MODE_INPUT);
        gpio_set_pull_mode(GPIO_AUX, GPIO_PULLUP_ONLY);
        s_aux_is_output = false;
    }
    return gpio_get_level(GPIO_AUX);
}
