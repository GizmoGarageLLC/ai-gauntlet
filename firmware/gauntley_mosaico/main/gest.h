// Gesture matching: plain C, no hardware, so it can be tested on a PC.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#define GP 32                        // points per gesture after resampling
#define GAXES 6
#define GTAKES 5                     // times a gesture is shown to him
#define GRAW 150                     // longest motion, samples at 50 Hz
typedef struct { int8_t p[GP][GAXES]; uint8_t len; } take_t;
typedef struct { take_t take[GTAKES]; uint8_t n; float limit; } gmodel_t;
bool gest_take(const float (*raw)[GAXES], int n, take_t *out);   // raw: gyro deg/s, then accel in g without gravity
float gest_distance(const take_t *a, const take_t *b);
float gest_score(const gmodel_t *m, const take_t *t);            // average of the two closest takes
void gest_fit(gmodel_t *m);                                      // sets limit from how much the takes differ
