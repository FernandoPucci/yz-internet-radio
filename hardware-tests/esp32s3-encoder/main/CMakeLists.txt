set(TFT_MAIN_DIR "${CMAKE_CURRENT_LIST_DIR}/../../esp32s3-tft/main")

idf_component_register(
    SRCS
        "app_main.c"
        "encoder_driver.c"
        "encoder_test_ui.c"
        "${TFT_MAIN_DIR}/display_platform.c"
        "${TFT_MAIN_DIR}/fonts/yz_font_liberation_sans_regular_16.c"
        "${TFT_MAIN_DIR}/fonts/yz_font_liberation_sans_bold_20.c"
        "${TFT_MAIN_DIR}/fonts/yz_font_liberation_sans_bold_italic_18.c"
        "${TFT_MAIN_DIR}/fonts/yz_font_dejavu_sans_bold_14.c"
    INCLUDE_DIRS
        "."
        "${TFT_MAIN_DIR}"
    REQUIRES
        esp_lcd_ili9341
        esp_driver_gpio
        esp_driver_spi
        esp_timer
        esp_lvgl_port
)
