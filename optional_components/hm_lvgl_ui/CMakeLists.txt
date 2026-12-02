idf_component_register(
    SRCS
        "src/cbin_font.c"
        "src/display_image_decoder.cc"
        "src/spi_lcd_panel.cc"
        "src/touch_ft6336.cc"
        "src/phase_b_display.cc"
        "src/compact_display.cc"
    INCLUDE_DIRS
        "include"
        "../../main"
    REQUIRES
        esp_driver_gpio
        esp_driver_i2c
        esp_driver_ledc
        esp_driver_spi
        esp_lcd
        esp_timer
        lvgl
        esp_lvgl_port
        esp_lcd_touch_ft5x06
        esp_lcd_touch_gt911
)

# Force LVGL itself to allocate its 1 MB builtin TLSF pool from PSRAM via lvgl_psram_pool.h
idf_component_get_property(lvgl_lib lvgl__lvgl COMPONENT_LIB)
target_include_directories(${lvgl_lib} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/include")
target_compile_definitions(${lvgl_lib} PRIVATE
    LV_MEM_POOL_INCLUDE=\"lvgl_psram_pool.h\"
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-missing-field-initializers)
