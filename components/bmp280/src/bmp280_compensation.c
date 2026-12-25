#include "bmp280_compensation.h"

#include <math.h>
#include <stddef.h>

static uint16_t read_u16_le(const uint8_t *data)
{
    return (uint16_t)data[0] | ((uint16_t)data[1] << 8U);
}

static int16_t read_i16_le(const uint8_t *data)
{
    return (int16_t)read_u16_le(data);
}

esp_err_t bmp280_parse_calibration(
    const uint8_t *data,
    size_t size,
    bmp280_calibration_t *calibration)
{
    if (data == NULL || calibration == NULL || size < 24U) {
        return ESP_ERR_INVALID_ARG;
    }

    *calibration = (bmp280_calibration_t) {
        .dig_t1 = read_u16_le(&data[0]),
        .dig_t2 = read_i16_le(&data[2]),
        .dig_t3 = read_i16_le(&data[4]),
        .dig_p1 = read_u16_le(&data[6]),
        .dig_p2 = read_i16_le(&data[8]),
        .dig_p3 = read_i16_le(&data[10]),
        .dig_p4 = read_i16_le(&data[12]),
        .dig_p5 = read_i16_le(&data[14]),
        .dig_p6 = read_i16_le(&data[16]),
        .dig_p7 = read_i16_le(&data[18]),
        .dig_p8 = read_i16_le(&data[20]),
        .dig_p9 = read_i16_le(&data[22]),
    };

    /*
     * dig_P1 is used as a divisor by Bosch's compensation algorithm. A zero
     * value means that the calibration block is invalid or unreadable.
     */
    return calibration->dig_p1 != 0U
               ? ESP_OK
               : ESP_ERR_INVALID_RESPONSE;
}

esp_err_t bmp280_compensate(
    const bmp280_calibration_t *calibration,
    int32_t raw_temperature,
    int32_t raw_pressure,
    float *temperature_c,
    float *pressure_hpa)
{
    if (calibration == NULL ||
        temperature_c == NULL ||
        pressure_hpa == NULL ||
        raw_temperature < 0 ||
        raw_pressure < 0 ||
        raw_temperature >= 0x100000 ||
        raw_pressure >= 0x100000) {
        return ESP_ERR_INVALID_ARG;
    }

    const int64_t temperature_delta =
        ((int64_t)raw_temperature >> 4) - calibration->dig_t1;
    const int64_t temperature_var2 =
        (((temperature_delta * temperature_delta) >> 12) *
         calibration->dig_t3) >> 14;
    const int64_t temperature_var1 =
        ((((int64_t)raw_temperature >> 3) -
          ((int64_t)calibration->dig_t1 << 1)) *
         calibration->dig_t2) >> 11;
    const int32_t t_fine =
        (int32_t)(temperature_var1 + temperature_var2);

    const int32_t temperature_x100 =
        (t_fine * 5 + 128) >> 8;
    *temperature_c = (float)temperature_x100 / 100.0F;

    int64_t pressure_var1 = (int64_t)t_fine - 128000LL;
    int64_t pressure_var2 =
        pressure_var1 * pressure_var1 * calibration->dig_p6;
    pressure_var2 +=
        pressure_var1 * (int64_t)calibration->dig_p5 * 131072LL;
    pressure_var2 +=
        (int64_t)calibration->dig_p4 * 34359738368LL;
    pressure_var1 =
        ((pressure_var1 * pressure_var1 * calibration->dig_p3) >> 8) +
        (pressure_var1 * (int64_t)calibration->dig_p2 * 4096LL);
    pressure_var1 =
        (((1LL << 47) + pressure_var1) * calibration->dig_p1) >> 33;
    if (pressure_var1 == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    int64_t pressure_x256 =
        (((int64_t)1048576 - raw_pressure) << 31) - pressure_var2;
    pressure_x256 = (pressure_x256 * 3125LL) / pressure_var1;
    pressure_var1 =
        ((int64_t)calibration->dig_p9 *
         ((pressure_x256 >> 13) * (pressure_x256 >> 13))) >> 25;
    pressure_var2 =
        ((int64_t)calibration->dig_p8 * pressure_x256) >> 19;
    pressure_x256 =
        ((pressure_x256 + pressure_var1 + pressure_var2) >> 8) +
        ((int64_t)calibration->dig_p7 * 16LL);

    *pressure_hpa = (float)pressure_x256 / 25600.0F;
    if (!isfinite(*temperature_c) ||
        !isfinite(*pressure_hpa) ||
        *pressure_hpa <= 0.0F) {
        return ESP_ERR_INVALID_STATE;
    }

    return ESP_OK;
}
