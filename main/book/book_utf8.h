/* 中文：阅读锚点使用严格 UTF-8 标量边界。/ English: Reader anchors use strict UTF-8 scalar boundaries. */
#pragma once
#include <stddef.h>
#include <stdint.h>

/// 解码一个非 NUL 标量，无效或截断返回 0。/ Decode one non-NUL scalar, returning zero for invalid or incomplete input.
static inline size_t book_utf8_scalar(const char *text, size_t n, uint32_t *cp) {
    if (!n) return 0;
    const unsigned char *p = (const unsigned char *)text;
    unsigned bytes = p[0] < 0x80 ? 1 : p[0] >= 0xc2 && p[0] <= 0xdf ? 2 :
        p[0] >= 0xe0 && p[0] <= 0xef ? 3 : p[0] >= 0xf0 && p[0] <= 0xf4 ? 4 : 0;
    if (!bytes || bytes > n || !p[0]) return 0;
    uint32_t value = p[0] & (bytes == 1 ? 0x7f : (1u << (7 - bytes)) - 1);
    for (unsigned i = 1; i < bytes; ++i) {
        if ((p[i] & 0xc0) != 0x80) return 0;
        value = (value << 6) | (p[i] & 0x3f);
    }
    if ((bytes == 2 && value < 0x80) || (bytes == 3 && value < 0x800) ||
        (bytes == 4 && value < 0x10000) || (value >= 0xd800 && value <= 0xdfff) || value > 0x10ffff) return 0;
    if (cp) *cp = value;
    return bytes;
}
