#pragma once

#include "esp_err.h"

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint16_t dig_t1;
    int16_t dig_t2;
    int16_t dig_t3;
    uint16_t dig_p1;
    int16_t dig_p2;
    int16_t dig_p3;
    int16_t dig_p4;
    int16_t dig_p5;
    int16_t dig_p6;
    int16_t dig_p7;
    int16_t dig_p8;
    int16_t dig_p9;
} bmp280_calibration_t;

esp_err_t bmp280_parse_calibration(
    const uint8_t *data,
    size_t size,
    bmp280_calibration_t *calibration);

esp_err_t bmp280_compensate(
    const bmp280_calibration_t *calibration,
    int32_t raw_temperature,
    int32_t raw_pressure,
    float *temperature_c,
    float *pressure_hpa);
