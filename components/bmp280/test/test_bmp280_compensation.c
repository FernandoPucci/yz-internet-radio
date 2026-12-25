#include "../src/bmp280_compensation.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>

static void test_bosch_reference_vector(void)
{
    const bmp280_calibration_t calibration = {
        .dig_t1 = 27504,
        .dig_t2 = 26435,
        .dig_t3 = -1000,
        .dig_p1 = 36477,
        .dig_p2 = -10685,
        .dig_p3 = 3024,
        .dig_p4 = 2855,
        .dig_p5 = 140,
        .dig_p6 = -7,
        .dig_p7 = 15500,
        .dig_p8 = -14600,
        .dig_p9 = 6000,
    };
    float temperature_c = 0.0F;
    float pressure_hpa = 0.0F;

    assert(bmp280_compensate(
               &calibration,
               519888,
               415148,
               &temperature_c,
               &pressure_hpa) == ESP_OK);
    assert(fabsf(temperature_c - 25.08F) < 0.01F);
    assert(fabsf(pressure_hpa - 1006.532F) < 0.1F);

    /*
     * Both ADC channels are 20-bit values. Values at and above 0x80000 are
     * valid and must not be rejected as invalid arguments.
     */
    assert(bmp280_compensate(
               &calibration,
               0x80000,
               415148,
               &temperature_c,
               &pressure_hpa) != ESP_ERR_INVALID_ARG);
}

static void test_calibration_little_endian_and_invalid_pressure_coefficient(void)
{
    const uint8_t data[] = {
        0x70, 0x6B, 0x43, 0x67, 0x18, 0xFC,
        0x7D, 0x8E, 0x43, 0xD6, 0xD0, 0x0B,
        0x27, 0x0B, 0x8C, 0x00, 0xF9, 0xFF,
        0x8C, 0x3C, 0xF0, 0xC6, 0x70, 0x17,
    };
    bmp280_calibration_t calibration = {0};

    assert(bmp280_parse_calibration(
               data,
               sizeof(data),
               &calibration) == ESP_OK);
    assert(calibration.dig_t1 == 27504U);
    assert(calibration.dig_t2 == 26435);
    assert(calibration.dig_t3 == -1000);
    assert(calibration.dig_p1 == 36477U);
    assert(calibration.dig_p9 == 6000);

    calibration.dig_p1 = 0U;
    float temperature_c = 0.0F;
    float pressure_hpa = 0.0F;
    assert(bmp280_compensate(
               &calibration,
               519888,
               415148,
               &temperature_c,
               &pressure_hpa) == ESP_ERR_INVALID_STATE);
}

int main(void)
{
    test_bosch_reference_vector();
    test_calibration_little_endian_and_invalid_pressure_coefficient();
    return 0;
}
