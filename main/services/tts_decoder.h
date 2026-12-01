/* 中文：按帧解码并输出 16 kHz 单声道。/ English: Decode frames to 16 kHz mono. */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct tts_decoder tts_decoder_t;
tts_decoder_t *tts_decoder_create(void);
void tts_decoder_destroy(tts_decoder_t *decoder);
void tts_decoder_reset(tts_decoder_t *decoder);
size_t tts_decoder_frame(tts_decoder_t *decoder, const uint8_t *source, size_t len,
                         const int16_t **pcm, size_t *count);
