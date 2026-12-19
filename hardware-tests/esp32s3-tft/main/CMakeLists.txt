idf_component_register(
    SRCS "display_bringup.c"
    INCLUDE_DIRS "."
    REQUIRES esp_lcd_ili9341 esp_driver_spi
)
