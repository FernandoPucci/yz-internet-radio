#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdbool.h>
#include <stdint.h>

static const char *TAG = "bmp280_probe";

/*
 * Gate 1 candidates only. These values must not be copied to board_config
 * until the exact board and the physical connection have been validated.
 */
#define BMP280_TEST_SDA_GPIO GPIO_NUM_21
#define BMP280_TEST_SCL_GPIO GPIO_NUM_47
#define BMP280_TEST_I2C_PORT I2C_NUM_0
#define BMP280_TEST_I2C_SPEED_HZ 100000U
#define BMP280_TEST_TRANSFER_TIMEOUT_MS 100
#define BMP280_REGISTER_CHIP_ID 0xD0U
#define BMP280_CHIP_ID 0x58U

static esp_err_t read_register(
    i2c_master_dev_handle_t device,
    uint8_t address,
    uint8_t *value)
{
    if (device == NULL || value == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    return i2c_master_transmit_receive(
        device,
        &address,
        sizeof(address),
        value,
        sizeof(*value),
        BMP280_TEST_TRANSFER_TIMEOUT_MS);
}

static esp_err_t inspect_responder(
    i2c_master_bus_handle_t bus,
    uint8_t address,
    bool *is_bmp280)
{
    if (bus == NULL || is_bmp280 == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *is_bmp280 = false;

    const i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = address,
        .scl_speed_hz = BMP280_TEST_I2C_SPEED_HZ,
    };
    i2c_master_dev_handle_t device = NULL;
    esp_err_t err = i2c_master_bus_add_device(
        bus,
        &device_config,
        &device);
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "address 0x%02X ACKed but device handle creation failed: %s",
            address,
            esp_err_to_name(err));
        return err;
    }

    uint8_t chip_id = 0;
    err = read_register(device, BMP280_REGISTER_CHIP_ID, &chip_id);
    if (err == ESP_OK) {
        const char *device_name =
            chip_id == BMP280_CHIP_ID ? "BMP280" : "other";
        ESP_LOGI(
            TAG,
            "address 0x%02X CHIP_ID=0x%02X (%s)",
            address,
            chip_id,
            device_name);
        *is_bmp280 = chip_id == BMP280_CHIP_ID;
    } else {
        ESP_LOGE(
            TAG,
            "address 0x%02X CHIP_ID read failed: %s",
            address,
            esp_err_to_name(err));
    }

    const esp_err_t remove_err = i2c_master_bus_rm_device(device);
    if (err == ESP_OK && remove_err != ESP_OK) {
        err = remove_err;
    }
    return err;
}

static esp_err_t scan_and_identify(
    i2c_master_bus_handle_t bus,
    uint8_t *response_count,
    bool *expected_address_found,
    bool *bmp280_found)
{
    if (bus == NULL ||
        response_count == NULL ||
        expected_address_found == NULL ||
        bmp280_found == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *response_count = 0;
    *expected_address_found = false;
    *bmp280_found = false;

    /*
     * Skip the reserved general-call and high-speed master codes. The
     * native driver performs the actual ACK/NACK probe.
     */
    for (uint8_t address = 0x03U; address <= 0x77U; ++address) {
        const esp_err_t probe_err = i2c_master_probe(
            bus,
            address,
            BMP280_TEST_TRANSFER_TIMEOUT_MS);
        if (probe_err == ESP_ERR_NOT_FOUND) {
            continue;
        }
        if (probe_err != ESP_OK) {
            ESP_LOGW(
                TAG,
                "probe address 0x%02X failed: %s",
                address,
                esp_err_to_name(probe_err));
            continue;
        }

        ++(*response_count);
        ESP_LOGI(TAG, "I2C responder detected at 0x%02X", address);
        if (address == 0x77U) {
            *expected_address_found = true;
        }

        bool is_bmp280 = false;
        const esp_err_t inspect_err = inspect_responder(
            bus,
            address,
            &is_bmp280);
        if (inspect_err != ESP_OK) {
            ESP_LOGW(
                TAG,
                "address 0x%02X inspection failed: %s",
                address,
                esp_err_to_name(inspect_err));
        }
        if (is_bmp280) {
            *bmp280_found = true;
        }
    }

    return ESP_OK;
}

void app_main(void)
{
    ESP_LOGI(
        TAG,
        "BMP280 Gate 1 probe; ESP-IDF %s",
        esp_get_idf_version());
    ESP_LOGI(
        TAG,
        "candidate wiring: SDA=GPIO%d SCL=GPIO%d expected_address=0x77",
        BMP280_TEST_SDA_GPIO,
        BMP280_TEST_SCL_GPIO);
    ESP_LOGW(
        TAG,
        "ACK alone is not BMP280 identification; CHIP_ID 0x58 is required");

    const i2c_master_bus_config_t bus_config = {
        .i2c_port = BMP280_TEST_I2C_PORT,
        .sda_io_num = BMP280_TEST_SDA_GPIO,
        .scl_io_num = BMP280_TEST_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = {
            /*
             * The module/bench wiring must still provide suitable 3.3 V
             * pull-ups. Internal pull-ups are enabled only as a fallback.
             */
            .enable_internal_pullup = true,
        },
    };

    i2c_master_bus_handle_t bus = NULL;
    esp_err_t err = i2c_new_master_bus(&bus_config, &bus);
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "I2C bus initialization failed: %s",
            esp_err_to_name(err));
        while (true) {
            vTaskDelay(pdMS_TO_TICKS(5000U));
        }
    }

    uint8_t response_count = 0;
    bool expected_address_found = false;
    bool bmp280_found = false;
    err = scan_and_identify(
        bus,
        &response_count,
        &expected_address_found,
        &bmp280_found);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C scan failed: %s", esp_err_to_name(err));
    }

    ESP_LOGI(
        TAG,
        "scan summary: responders=%u address_0x77=%s chip_id_0x58=%s",
        (unsigned)response_count,
        expected_address_found ? "yes" : "no",
        bmp280_found ? "yes" : "no");
    if (expected_address_found && bmp280_found) {
        ESP_LOGI(
            TAG,
            "BMP280 identification passed at the expected 0x77 address");
    } else {
        ESP_LOGW(
            TAG,
            "BMP280 identification not confirmed; inspect wiring, SDO/CSB, "
            "pull-ups, address and module variant");
    }

    /*
     * Keep the bus alive so the final serial summary remains visible. Reset
     * the board to repeat the scan after changing the wiring.
     */
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(5000U));
    }
}
