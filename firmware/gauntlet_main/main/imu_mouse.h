// Air mouse: the board's QMI8658 6-axis IMU turns hand motion into pointer motion.
// Turn the back of the hand left/right -> pointer X; tilt it up/down -> pointer Y.
// Only active in PC mode while "AIR" is switched on; pauses when the palm is turned up.
#pragma once
#include <stdbool.h>
#include "esp_err.h"

esp_err_t imu_mouse_start(void);   // after ui_init() (the BSP has the I2C bus up by then)
bool imu_mouse_available(void);
void imu_mouse_enable(bool on);
bool imu_mouse_enabled(void);
void imu_mouse_recalibrate(void);  // hold the hand still ~1 s
