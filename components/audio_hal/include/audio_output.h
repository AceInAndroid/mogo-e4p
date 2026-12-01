/* 中文：E-INK4 Plus 播放输出，调用者独占从打开到关闭。/ English: E-INK4 Plus playback, exclusively owned by the caller from open to close. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "bt_audio_protocol.h"

#define AUDIO_OUTPUT_RATE 16000u

typedef enum { AUDIO_OUTPUT_SPEAKER, AUDIO_OUTPUT_HEADSET } audio_output_route_t;
typedef bool (*audio_output_cancel_fn)(void);
/// 地址为可选的 12 位十六进制配对地址。/ Address is an optional 12-digit hexadecimal pairing target.
esp_err_t audio_output_open(audio_output_route_t route, const char *address, audio_output_cancel_fn cancel);
esp_err_t audio_output_write_pcm(const int16_t *samples, size_t count, audio_output_cancel_fn cancel);
esp_err_t audio_output_scan(bt_audio_device_t *devices, size_t capacity, size_t *count, audio_output_cancel_fn cancel);
/// 仅切换协处理器模式，不分配 I2S。空地址选择本机输出。/ Select the coprocessor route without opening I2S. An empty address selects local output.
esp_err_t audio_output_select(const char *address, audio_output_cancel_fn cancel);
esp_err_t audio_output_drain(audio_output_cancel_fn cancel);
/// 后续 PCM 在 120 ms 内淡出。/ Fade subsequent PCM over 120 ms.
void audio_output_fade(void);
void audio_output_volume(int percent);
int audio_output_get_volume(void);
void audio_output_close(void);
