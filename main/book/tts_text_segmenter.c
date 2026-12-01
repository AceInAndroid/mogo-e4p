/* 中文：保留 UTF-8 边界与原文章节偏移。/ English: Preserve UTF-8 boundaries and chapter offsets. */
#include "tts_text_segmenter.h"
#include "book_utf8.h"

static bool space(uint32_t cp) {
    return cp == ' ' || cp == '\t' || cp == '\r' || cp == '\n' || cp == 0x3000 || cp == 0xa0;
}

static bool terminal(uint32_t cp) {
    return cp == '.' || cp == '!' || cp == '?' || cp == ';' || cp == '\n' ||
           cp == 0x3002 || cp == 0xff01 || cp == 0xff1f || cp == 0xff1b;
}

bool tts_sentence_next(const char *text, size_t length, size_t chapter, size_t offset, tts_anchor_t *out) {
    if (!text || !out || offset >= length) return false;
    uint32_t cp;
    size_t bytes;
    while (offset < length) {
        bytes = book_utf8_scalar(text + offset, length - offset, &cp);
        if (bytes && !space(cp)) break;
        offset += bytes ? bytes : 1;
    }
    if (offset == length) return false;
    size_t end = offset, last_content = offset, comma = offset;
    while (end < length) {
        bytes = book_utf8_scalar(text + end, length - end, &cp);
        if (!bytes || end - offset + bytes > TTS_SENTENCE_BYTES) break;
        end += bytes;
        if (!space(cp)) last_content = end;
        if (cp == ',' || cp == 0xff0c || cp == 0x3001) comma = end;
        if (end - offset >= 30 && terminal(cp)) break;
    }
    if (end != length && end - offset >= TTS_SENTENCE_BYTES - 3 && !terminal(cp) && comma - offset >= 30)
        last_content = comma;
    *out = (tts_anchor_t){chapter, offset, last_content};
    return last_content > offset;
}
