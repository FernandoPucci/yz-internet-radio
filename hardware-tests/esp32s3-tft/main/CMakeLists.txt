idf_component_register(
    SRCS "display_bringup.c"
    INCLUDE_DIRS "."
    REQUIRES esp_lcd_ili9341 esp_driver_spi esp_timer
    EMBED_FILES
        "boot_splash_rgb565.bin"
        "font_gallery.bin"
)
