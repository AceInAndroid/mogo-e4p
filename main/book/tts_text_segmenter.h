/* 中文：以解析正文的字节区间表示朗读句。/ English: Represent spoken sentences by byte ranges in the parsed text. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TTS_SENTENCE_BYTES 180u

typedef struct {
    size_t chapter, start, end;
} tts_anchor_t;

bool tts_sentence_next(const char *text, size_t length, size_t chapter, size_t offset, tts_anchor_t *out);
