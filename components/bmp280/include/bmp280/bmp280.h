#pragma once

#include "driver/gpio.h"
#include "driver/i2c_types.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#include <stdbool.h>
#include <stdint.h>

#define BMP280_CHIP_ID 0x58U
#define BMP280_DEFAULT_I2C_ADDRESS 0x77U
#define BMP280_DEFAULT_I2C_SPEED_HZ 100000U
#define BMP280_DEFAULT_SAMPLE_PERIOD_MS 5000U
#define BMP280_DEFAULT_RETRY_PERIOD_MS 5000U
#define BMP280_DEFAULT_TRANSFER_TIMEOUT_MS 100U
#define BMP280_DEFAULT_TASK_STACK_SIZE 4096U
#define BMP280_DEFAULT_TASK_PRIORITY 4U

typedef struct bmp280 bmp280_t;

typedef struct {
    bool initialized;
    bool valid;
    bool ever_valid;
    float temperature_c;
    float pressure_hpa;
    int64_t timestamp_us;
    esp_err_t last_error;
} bmp280_snapshot_t;

typedef void (*bmp280_snapshot_sink_t)(
    const bmp280_snapshot_t *snapshot,
    void *context);

typedef struct {
    gpio_num_t sda_gpio;
    gpio_num_t scl_gpio;
    i2c_port_num_t i2c_port;
    uint16_t i2c_address;
    uint32_t i2c_speed_hz;
    uint32_t sample_period_ms;
    uint32_t retry_period_ms;
    int transfer_timeout_ms;
    uint32_t task_stack_size;
    UBaseType_t task_priority;
    bmp280_snapshot_sink_t snapshot_sink;
    void *snapshot_sink_context;
} bmp280_config_t;

void bmp280_config_default(bmp280_config_t *config);

esp_err_t bmp280_create(
    bmp280_t **sensor,
    const bmp280_config_t *config);

/*
 * initialize() allocates the native I2C bus and device handle. Sensor
 * identification and calibration are performed by the worker task so an
 * absent or disconnected optional sensor does not block firmware startup.
 */
esp_err_t bmp280_initialize(bmp280_t *sensor);
esp_err_t bmp280_start(bmp280_t *sensor);
esp_err_t bmp280_stop(bmp280_t *sensor);
esp_err_t bmp280_deinitialize(bmp280_t *sensor);
esp_err_t bmp280_destroy(bmp280_t *sensor);

esp_err_t bmp280_get_snapshot(
    bmp280_t *sensor,
    bmp280_snapshot_t *snapshot);
