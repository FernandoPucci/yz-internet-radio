idf_component_register(
    SRCS
        "boot_splash.c"
        "main_ui.c"
        "fonts/yz_font_liberation_sans_regular_16.c"
        "fonts/yz_font_liberation_sans_bold_20.c"
        "fonts/yz_font_liberation_sans_bold_28.c"
        "fonts/yz_font_liberation_sans_bold_italic_18.c"
        "fonts/yz_font_dejavu_sans_bold_14.c"
    INCLUDE_DIRS "include"
    REQUIRES
        display_platform
        esp_hw_support
        firmware_version
        esp_lvgl_port
        lvgl
    EMBED_FILES
        "boot_splash_rgb565.bin"
)

