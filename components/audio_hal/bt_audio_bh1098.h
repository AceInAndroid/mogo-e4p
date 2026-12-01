/* 中文：板级串口由音频 HAL 独占。/ English: The audio HAL exclusively owns the board's audio UART. */
#pragma once
#include "audio_output.h"
#include "bt_audio_protocol.h"
esp_err_t bt_audio_open(audio_output_route_t route, const char *address, audio_output_cancel_fn cancel);
esp_err_t bt_audio_scan(bt_audio_device_t *devices, size_t capacity, size_t *count, audio_output_cancel_fn cancel);
void bt_audio_close(void);
