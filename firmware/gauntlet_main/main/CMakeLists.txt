idf_component_register(
    SRCS "main.c" "ui.c" "audio.c" "net.c" "claude.c" "elevenlabs.c"
         "usb_input.c" "ble_hid.c" "gpio_ext.c" "pc_link.c" "imu_mouse.c"
    INCLUDE_DIRS "."
    REQUIRES nvs_flash esp_wifi esp_netif esp_event esp_http_client esp-tls
             mbedtls json driver esp_driver_gpio esp_driver_i2c bt esp_hid usb esp_timer
)
