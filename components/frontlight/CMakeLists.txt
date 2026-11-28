# 双路冷/暖前光：只依赖 LEDC、GPIO 与定时渐变所需内核服务。/ Dual cold/warm frontlight: LEDC, GPIO, and timer/sync primitives only.
idf_component_register(
    SRCS "frontlight.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_ledc esp_driver_gpio log
    PRIV_REQUIRES esp_timer freertos
)
