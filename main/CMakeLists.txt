set(MAIN_SRCS
    "main.cc"
    "board/assets_partition.cc"
    "audio/afe_engine.cc"
    "audio/audio_pipeline.cc"
    "protocol/northbound_frames.cc"
    "protocol/northbound_client.cc"
    "protocol/discovery.cc"
    "net/wifi_provisioning.cc"
    "net/weather_fetcher.cc"
    "ui/ui_log.cc"
)

set(MAIN_REQUIRES
    app_update
    esp_driver_gpio
    esp_driver_i2c
    esp_driver_i2s
    esp_driver_spi
    esp_adc
    esp_event
    esp_http_client
    esp_http_server
    esp_netif
    esp_partition
    esp_timer
    esp_wifi
    cjson
    lwip
    mbedtls
    nvs_flash
    spi_flash
    esp_codec_dev
    esp-sr
    button
    led_strip
)

if(CONFIG_HM_BOARD_CHD_BOX_LCD35)
    list(APPEND MAIN_SRCS
        "board/box_audio_codec.cc"
        "board/chd_box_lcd35.cc"
        "board/chd_camera.cc"
    )
    list(APPEND MAIN_REQUIRES
        esp32-camera
        esp_driver_ledc
    )
elseif(CONFIG_HM_BOARD_XINGZHI_CUBE_154)
    list(APPEND MAIN_SRCS
        "board/simplex_audio_codec.cc"
        "board/xingzhi_cube_154.cc"
    )
elseif(CONFIG_HM_BOARD_HEADLESS_GENERIC)
    list(APPEND MAIN_SRCS
        "board/simplex_audio_codec.cc"
        "board/generic_headless.cc"
        "ui/headless_led_ui.cc"
    )
endif()

if(NOT "$ENV{HM_HEADLESS_BUILD}" STREQUAL "1" AND NOT CONFIG_HM_UI_NONE)
    list(APPEND MAIN_REQUIRES hm_lvgl_ui)
endif()

idf_component_register(
    SRCS ${MAIN_SRCS}
    INCLUDE_DIRS "."
    REQUIRES ${MAIN_REQUIRES}
)
