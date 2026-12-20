#pragma once

/*
 * Only assignments already validated on the physical test setup belong here.
 * Unvalidated peripherals must not receive GPIOs through this component.
 */

#define YZ_BOARD_TFT_SCLK_GPIO 12
#define YZ_BOARD_TFT_MOSI_GPIO 11
#define YZ_BOARD_TFT_CS_GPIO   10
#define YZ_BOARD_TFT_DC_GPIO   9
#define YZ_BOARD_TFT_RST_GPIO  8

#define YZ_BOARD_ENCODER1_CLK_GPIO 4
#define YZ_BOARD_ENCODER1_DT_GPIO  5
#define YZ_BOARD_ENCODER1_SW_GPIO  6

