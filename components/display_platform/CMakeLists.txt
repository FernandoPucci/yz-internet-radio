idf_component_register(
    SRCS "display_platform.c"
    INCLUDE_DIRS "include"
    REQUIRES
        board_config
        esp_lcd_ili9341
        esp_driver_spi
        esp_timer
        lvgl
)

