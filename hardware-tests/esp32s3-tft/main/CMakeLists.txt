idf_component_register(
    SRCS
        "main.c"
        "display_platform.c"
        "boot_splash.c"
        "main_ui.c"
        "fonts/yz_font_liberation_sans_regular_16.c"
        "fonts/yz_font_liberation_sans_bold_20.c"
        "fonts/yz_font_liberation_sans_bold_italic_18.c"
        "fonts/yz_font_dejavu_sans_bold_14.c"
    INCLUDE_DIRS "."
    REQUIRES esp_lcd_ili9341 esp_driver_spi esp_timer esp_lvgl_port
    EMBED_FILES
        "boot_splash_rgb565.bin"
)
