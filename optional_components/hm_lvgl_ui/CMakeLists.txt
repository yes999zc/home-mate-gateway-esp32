set(UI_SRCS
    "src/cbin_font.c"
    "src/display_image_decoder.cc"
    "src/spi_lcd_panel.cc"
    "src/touch_ft6336.cc"
)
set(UI_EMBED_FILES "")

if(CONFIG_HM_UI_LANDSCAPE_35)
    list(APPEND UI_SRCS
        "src/phase_b_display.cc"
        "src/views/view_anime_theater.cc"
        "src/views/view_anime_pop.cc"
        "src/views/view_paper_clock.cc"
        "src/views/view_cyber_deck.cc"
        "src/views/view_arcade_lab.cc"
    )
    list(APPEND UI_EMBED_FILES
        "assets/ui/s1_bg.jpg"
        "assets/ui/s2_bg.jpg"
        "assets/ui/s1_pose_idle.png"
        "assets/ui/s1_pose_speak.png"
        "assets/ui/s1_pose_music_think.png"
        "assets/ui/s1_pose_sleep.png"
        "assets/ui/s1_diff_blink.png"
        "assets/ui/s1_diff_listen.png"
        "assets/ui/s1_diff_mouth_mid.png"
        "assets/ui/s1_diff_mouth_wide.png"
        "assets/ui/s1_diff_blush.png"
        "assets/ui/s1_diff_dizzy.png"
        "assets/ui/s1_diff_wink.png"
        "assets/ui/s2_pose_idle.png"
        "assets/ui/s2_pose_speak.png"
        "assets/ui/s2_pose_music_think.png"
        "assets/ui/s2_pose_sleep.png"
        "assets/ui/s2_diff_blink.png"
        "assets/ui/s2_diff_mouth_mid.png"
        "assets/ui/s2_diff_mouth_wide.png"
        "assets/ui/s2_diff_wink.png"
        "assets/ui/s5_game_icon.png"
        "assets/icons/ic_mic_on.png"
        "assets/icons/ic_mic_off.png"
        "assets/icons/ic_mic_on_cyan.png"
        "assets/icons/ic_mic_on_ink.png"
        "assets/icons/ic_wave.png"
        "assets/icons/ic_music.png"
        "assets/icons/ic_heart.png"
        "assets/icons/ic_sparkle.png"
        "assets/icons/ic_diag.png"
        "assets/icons/ic_wx_sun.png"
        "assets/icons/ic_wx_cloud.png"
        "assets/icons/ic_wx_rain.png"
        "assets/icons/ic_wx_snow.png"
    )
elseif(CONFIG_HM_UI_COMPACT)
    list(APPEND UI_SRCS
        "src/compact_display.cc"
    )
endif()

idf_component_register(
    SRCS ${UI_SRCS}
    EMBED_FILES ${UI_EMBED_FILES}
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
