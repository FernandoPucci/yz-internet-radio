#include "bmp280/bmp280.h"

#include "bmp280_compensation.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "bmp280";

#define BMP280_REGISTER_CALIBRATION 0x88U
#define BMP280_REGISTER_STATUS 0xF3U
#define BMP280_REGISTER_CONTROL_MEAS 0xF4U
#define BMP280_REGISTER_CONFIG 0xF5U
#define BMP280_REGISTER_PRESSURE_DATA 0xF7U
#define BMP280_REGISTER_CHIP_ID 0xD0U
#define BMP280_CONTROL_MEAS_FORCED_X2_X4 0x4DU
#define BMP280_STATUS_MEASURING 0x08U
#define BMP280_CALIBRATION_SIZE 24U
#define BMP280_RAW_DATA_SIZE 6U
#define BMP280_MAX_MEASUREMENT_WAIT_MS 100U

struct bmp280 {
    bmp280_config_t config;
    i2c_master_bus_handle_t bus;
    i2c_master_dev_handle_t device;
    SemaphoreHandle_t snapshot_mutex;
    SemaphoreHandle_t stopped;
    TaskHandle_t task;
    volatile bool running;
    bool task_started;
    bool lifecycle_initialized;
    bool sensor_ready;
    bmp280_calibration_t calibration;
    bmp280_snapshot_t snapshot;
};

static esp_err_t write_register(
    bmp280_t *sensor,
    uint8_t address,
    uint8_t value)
{
    const uint8_t data[] = {address, value};
    return i2c_master_transmit(
        sensor->device,
        data,
        sizeof(data),
        sensor->config.transfer_timeout_ms);
}

static esp_err_t read_registers(
    bmp280_t *sensor,
    uint8_t address,
    uint8_t *data,
    size_t size)
{
    return i2c_master_transmit_receive(
        sensor->device,
        &address,
        sizeof(address),
        data,
        size,
        sensor->config.transfer_timeout_ms);
}

static void publish_snapshot(bmp280_t *sensor)
{
    bmp280_snapshot_t snapshot;
    if (xSemaphoreTake(sensor->snapshot_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    snapshot = sensor->snapshot;
    xSemaphoreGive(sensor->snapshot_mutex);

    if (sensor->config.snapshot_sink != NULL) {
        sensor->config.snapshot_sink(
            &snapshot,
            sensor->config.snapshot_sink_context);
    }
}

static void set_snapshot_error(
    bmp280_t *sensor,
    esp_err_t error)
{
    if (xSemaphoreTake(sensor->snapshot_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    sensor->snapshot.initialized = sensor->sensor_ready;
    sensor->snapshot.valid = false;
    sensor->snapshot.last_error = error;
    xSemaphoreGive(sensor->snapshot_mutex);
}

static esp_err_t prepare_sensor(bmp280_t *sensor)
{
    esp_err_t err = i2c_master_probe(
        sensor->bus,
        sensor->config.i2c_address,
        sensor->config.transfer_timeout_ms);
    if (err != ESP_OK) {
        return err;
    }

    uint8_t chip_id = 0;
    err = read_registers(
        sensor,
        BMP280_REGISTER_CHIP_ID,
        &chip_id,
        sizeof(chip_id));
    if (err != ESP_OK) {
        return err;
    }
    if (chip_id != BMP280_CHIP_ID) {
        ESP_LOGE(
            TAG,
            "unexpected CHIP_ID=0x%02X at address 0x%02X; expected BMP280 "
            "0x%02X",
            chip_id,
            sensor->config.i2c_address,
            BMP280_CHIP_ID);
        return ESP_ERR_NOT_SUPPORTED;
    }

    uint8_t calibration_data[BMP280_CALIBRATION_SIZE];
    err = read_registers(
        sensor,
        BMP280_REGISTER_CALIBRATION,
        calibration_data,
        sizeof(calibration_data));
    if (err != ESP_OK) {
        return err;
    }

    bmp280_calibration_t calibration;
    err = bmp280_parse_calibration(
        calibration_data,
        sizeof(calibration_data),
        &calibration);
    if (err != ESP_OK) {
        return err;
    }

    /*
     * Forced mode is selected for every acquisition. The IIR filter is off;
     * the five-second application period already provides temporal spacing
     * without presenting filtered/stale values as fresh measurements.
     */
    err = write_register(sensor, BMP280_REGISTER_CONFIG, 0x00U);
    if (err != ESP_OK) {
        return err;
    }
    err = write_register(
        sensor,
        BMP280_REGISTER_CONTROL_MEAS,
        0x00U);
    if (err != ESP_OK) {
        return err;
    }

    sensor->calibration = calibration;
    sensor->sensor_ready = true;
    if (xSemaphoreTake(sensor->snapshot_mutex, portMAX_DELAY) == pdTRUE) {
        sensor->snapshot.initialized = true;
        sensor->snapshot.last_error = ESP_OK;
        xSemaphoreGive(sensor->snapshot_mutex);
    }
    ESP_LOGI(
        TAG,
        "BMP280 ready: address=0x%02X SDA=%d SCL=%d",
        sensor->config.i2c_address,
        sensor->config.sda_gpio,
        sensor->config.scl_gpio);
    return ESP_OK;
}

static esp_err_t wait_for_measurement(bmp280_t *sensor)
{
    for (uint32_t elapsed_ms = 0;
         elapsed_ms < BMP280_MAX_MEASUREMENT_WAIT_MS;
         ++elapsed_ms) {
        uint8_t status = 0;
        esp_err_t err = read_registers(
            sensor,
            BMP280_REGISTER_STATUS,
            &status,
            sizeof(status));
        if (err != ESP_OK) {
            return err;
        }
        if ((status & BMP280_STATUS_MEASURING) == 0U) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(1U));
    }
    return ESP_ERR_TIMEOUT;
}

static esp_err_t read_measurement(
    bmp280_t *sensor,
    float *temperature_c,
    float *pressure_hpa)
{
    esp_err_t err = write_register(
        sensor,
        BMP280_REGISTER_CONTROL_MEAS,
        BMP280_CONTROL_MEAS_FORCED_X2_X4);
    if (err != ESP_OK) {
        return err;
    }

    err = wait_for_measurement(sensor);
    if (err != ESP_OK) {
        return err;
    }

    uint8_t raw_data[BMP280_RAW_DATA_SIZE];
    err = read_registers(
        sensor,
        BMP280_REGISTER_PRESSURE_DATA,
        raw_data,
        sizeof(raw_data));
    if (err != ESP_OK) {
        return err;
    }

    const int32_t raw_pressure =
        ((int32_t)raw_data[0] << 12) |
        ((int32_t)raw_data[1] << 4) |
        ((int32_t)raw_data[2] >> 4);
    const int32_t raw_temperature =
        ((int32_t)raw_data[3] << 12) |
        ((int32_t)raw_data[4] << 4) |
        ((int32_t)raw_data[5] >> 4);
    return bmp280_compensate(
        &sensor->calibration,
        raw_temperature,
        raw_pressure,
        temperature_c,
        pressure_hpa);
}

static void update_valid_snapshot(
    bmp280_t *sensor,
    float temperature_c,
    float pressure_hpa)
{
    if (xSemaphoreTake(sensor->snapshot_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    sensor->snapshot.initialized = true;
    sensor->snapshot.valid = true;
    sensor->snapshot.ever_valid = true;
    sensor->snapshot.temperature_c = temperature_c;
    sensor->snapshot.pressure_hpa = pressure_hpa;
    sensor->snapshot.timestamp_us = esp_timer_get_time();
    sensor->snapshot.last_error = ESP_OK;
    xSemaphoreGive(sensor->snapshot_mutex);
}

static void bmp280_task(void *context)
{
    bmp280_t *sensor = (bmp280_t *)context;
    ESP_LOGI(TAG, "BMP280 acquisition task started");

    while (sensor->running) {
        esp_err_t err = ESP_OK;
        if (!sensor->sensor_ready) {
            err = prepare_sensor(sensor);
            if (err != ESP_OK) {
                set_snapshot_error(sensor, err);
                ESP_LOGW(
                    TAG,
                    "BMP280 unavailable; retrying in %" PRIu32 " ms: %s",
                    sensor->config.retry_period_ms,
                    esp_err_to_name(err));
            }
        }

        if (err == ESP_OK && sensor->sensor_ready) {
            float temperature_c = 0.0F;
            float pressure_hpa = 0.0F;
            err = read_measurement(
                sensor,
                &temperature_c,
                &pressure_hpa);
            if (err == ESP_OK) {
                update_valid_snapshot(
                    sensor,
                    temperature_c,
                    pressure_hpa);
                ESP_LOGI(
                    TAG,
                    "reading: temperature=%.2f C pressure=%.2f hPa",
                    temperature_c,
                    pressure_hpa);
            } else {
                sensor->sensor_ready = false;
                set_snapshot_error(sensor, err);
                ESP_LOGW(
                    TAG,
                    "BMP280 reading failed; retrying in %" PRIu32 " ms: %s",
                    sensor->config.retry_period_ms,
                    esp_err_to_name(err));
            }
        }

        publish_snapshot(sensor);
        const uint32_t delay_ms =
            err == ESP_OK
                ? sensor->config.sample_period_ms
                : sensor->config.retry_period_ms;
        vTaskDelay(pdMS_TO_TICKS(delay_ms));
    }

    sensor->task = NULL;
    xSemaphoreGive(sensor->stopped);
    vTaskDelete(NULL);
}

void bmp280_config_default(bmp280_config_t *config)
{
    if (config == NULL) {
        return;
    }
    *config = (bmp280_config_t) {
        .sda_gpio = GPIO_NUM_NC,
        .scl_gpio = GPIO_NUM_NC,
        .i2c_port = I2C_NUM_0,
        .i2c_address = BMP280_DEFAULT_I2C_ADDRESS,
        .i2c_speed_hz = BMP280_DEFAULT_I2C_SPEED_HZ,
        .sample_period_ms = BMP280_DEFAULT_SAMPLE_PERIOD_MS,
        .retry_period_ms = BMP280_DEFAULT_RETRY_PERIOD_MS,
        .transfer_timeout_ms = BMP280_DEFAULT_TRANSFER_TIMEOUT_MS,
        .task_stack_size = BMP280_DEFAULT_TASK_STACK_SIZE,
        .task_priority = BMP280_DEFAULT_TASK_PRIORITY,
    };
}

static esp_err_t validate_config(const bmp280_config_t *config)
{
    if (config == NULL ||
        config->sda_gpio < 0 ||
        config->scl_gpio < 0 ||
        config->i2c_port < 0 ||
        config->i2c_address > 0x7FU ||
        config->i2c_speed_hz == 0U ||
        config->sample_period_ms == 0U ||
        config->retry_period_ms == 0U ||
        config->transfer_timeout_ms <= 0 ||
        config->task_stack_size == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    if (config->task_priority >= configMAX_PRIORITIES) {
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

esp_err_t bmp280_create(
    bmp280_t **sensor,
    const bmp280_config_t *config)
{
    ESP_RETURN_ON_FALSE(
        sensor != NULL && *sensor == NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid sensor output");
    ESP_RETURN_ON_ERROR(
        validate_config(config),
        TAG,
        "invalid BMP280 configuration");

    bmp280_t *created = calloc(1, sizeof(*created));
    ESP_RETURN_ON_FALSE(
        created != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "BMP280 allocation failed");
    created->config = *config;
    created->snapshot.last_error = ESP_ERR_INVALID_STATE;
    created->snapshot_mutex = xSemaphoreCreateMutex();
    created->stopped = xSemaphoreCreateBinary();
    if (created->snapshot_mutex == NULL || created->stopped == NULL) {
        if (created->snapshot_mutex != NULL) {
            vSemaphoreDelete(created->snapshot_mutex);
        }
        if (created->stopped != NULL) {
            vSemaphoreDelete(created->stopped);
        }
        free(created);
        return ESP_ERR_NO_MEM;
    }
    *sensor = created;
    return ESP_OK;
}

esp_err_t bmp280_initialize(bmp280_t *sensor)
{
    ESP_RETURN_ON_FALSE(
        sensor != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "sensor is null");
    ESP_RETURN_ON_FALSE(
        !sensor->lifecycle_initialized,
        ESP_ERR_INVALID_STATE,
        TAG,
        "sensor already initialized");

    const i2c_master_bus_config_t bus_config = {
        .i2c_port = sensor->config.i2c_port,
        .sda_io_num = sensor->config.sda_gpio,
        .scl_io_num = sensor->config.scl_gpio,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = {
            .enable_internal_pullup = true,
        },
    };
    esp_err_t err = i2c_new_master_bus(&bus_config, &sensor->bus);
    if (err != ESP_OK) {
        return err;
    }

    const i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = sensor->config.i2c_address,
        .scl_speed_hz = sensor->config.i2c_speed_hz,
    };
    err = i2c_master_bus_add_device(
        sensor->bus,
        &device_config,
        &sensor->device);
    if (err != ESP_OK) {
        (void)i2c_del_master_bus(sensor->bus);
        sensor->bus = NULL;
        return err;
    }

    sensor->lifecycle_initialized = true;
    return ESP_OK;
}

esp_err_t bmp280_start(bmp280_t *sensor)
{
    ESP_RETURN_ON_FALSE(
        sensor != NULL && sensor->lifecycle_initialized,
        ESP_ERR_INVALID_STATE,
        TAG,
        "sensor is not initialized");
    ESP_RETURN_ON_FALSE(
        !sensor->task_started,
        ESP_ERR_INVALID_STATE,
        TAG,
        "sensor already started");

    xSemaphoreTake(sensor->stopped, 0);
    sensor->running = true;
    if (xTaskCreate(
            bmp280_task,
            "bmp280",
            sensor->config.task_stack_size,
            sensor,
            sensor->config.task_priority,
            &sensor->task) != pdPASS) {
        sensor->running = false;
        return ESP_ERR_NO_MEM;
    }
    sensor->task_started = true;
    return ESP_OK;
}

esp_err_t bmp280_stop(bmp280_t *sensor)
{
    ESP_RETURN_ON_FALSE(
        sensor != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "sensor is null");
    if (!sensor->task_started) {
        return ESP_OK;
    }

    sensor->running = false;
    if (sensor->task != NULL) {
        xTaskAbortDelay(sensor->task);
    }
    if (xSemaphoreTake(sensor->stopped, pdMS_TO_TICKS(500)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    sensor->task_started = false;
    return ESP_OK;
}

esp_err_t bmp280_deinitialize(bmp280_t *sensor)
{
    ESP_RETURN_ON_FALSE(
        sensor != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "sensor is null");
    ESP_RETURN_ON_ERROR(
        bmp280_stop(sensor),
        TAG,
        "sensor stop failed");
    if (!sensor->lifecycle_initialized) {
        return ESP_OK;
    }

    esp_err_t err = ESP_OK;
    if (sensor->device != NULL) {
        err = i2c_master_bus_rm_device(sensor->device);
        sensor->device = NULL;
    }
    if (sensor->bus != NULL) {
        const esp_err_t bus_err = i2c_del_master_bus(sensor->bus);
        sensor->bus = NULL;
        if (err == ESP_OK) {
            err = bus_err;
        }
    }
    if (err == ESP_OK) {
        sensor->lifecycle_initialized = false;
        sensor->sensor_ready = false;
    }
    return err;
}

esp_err_t bmp280_destroy(bmp280_t *sensor)
{
    ESP_RETURN_ON_FALSE(
        sensor != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "sensor is null");
    esp_err_t err = bmp280_deinitialize(sensor);
    if (err != ESP_OK) {
        return err;
    }
    vSemaphoreDelete(sensor->snapshot_mutex);
    vSemaphoreDelete(sensor->stopped);
    free(sensor);
    return ESP_OK;
}

esp_err_t bmp280_get_snapshot(
    bmp280_t *sensor,
    bmp280_snapshot_t *snapshot)
{
    ESP_RETURN_ON_FALSE(
        sensor != NULL && snapshot != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid snapshot arguments");
    if (xSemaphoreTake(sensor->snapshot_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    *snapshot = sensor->snapshot;
    xSemaphoreGive(sensor->snapshot_mutex);
    return ESP_OK;
}
