idf_component_register(SRCS "audio_output.c" "bt_audio_bh1098.c" "bt_audio_protocol.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES board_support esp_driver_i2s esp_driver_uart esp_timer freertos)
