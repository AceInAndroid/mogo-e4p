/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：有界离线书内全文搜索实现，按 UTF-8 字符边界截取摘要并折叠空白。
 * English: Bounded offline in-book search implementation with UTF-8 safe snippet extraction and whitespace folding.
 */
#include "book_text_search.h"
#include <string.h>

static inline unsigned char fold_ascii(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

static size_t utf8_floor(const char *s, size_t pos) {
    while (pos > 0 && ((unsigned char)s[pos] & 0xc0u) == 0x80u) --pos;
    return pos;
}

static size_t utf8_ceil(const char *s, size_t len, size_t pos) {
    if (pos >= len) return len;
    while (pos < len && ((unsigned char)s[pos] & 0xc0u) == 0x80u) ++pos;
    return pos;
}

static void build_snippet(const char *text, size_t text_len, size_t match_pos, size_t match_len,
                          char *dst, size_t cap) {
    if (!cap) return;
    size_t start = match_pos > 24 ? utf8_floor(text, match_pos - 24) : 0;
    size_t end = match_pos + match_len + 56;
    if (end > text_len) end = text_len;
    else end = utf8_floor(text, end);
    size_t out = 0;
    if (start > 0 && out + 3 < cap) {
        memcpy(dst + out, "…", 3);
        out += 3;
    }
    bool last_space = false;
    for (size_t i = start; i < end && out + 1 < cap; ) {
        unsigned char c = (unsigned char)text[i];
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!last_space && out > 0) {
                dst[out++] = ' ';
                last_space = true;
            }
            ++i;
            continue;
        }
        size_t char_end = utf8_ceil(text, end, i + 1);
        size_t char_len = char_end - i;
        if (out + char_len + 4 >= cap) break;
        memcpy(dst + out, text + i, char_len);
        out += char_len;
        last_space = false;
        i = char_end;
    }
    if (end < text_len && out + 3 < cap) {
        memcpy(dst + out, "…", 3);
        out += 3;
    }
    dst[out] = 0;
}

void book_text_search_reset(book_text_search_t *s) {
    if (!s) return;
    s->count = 0;
    s->truncated = false;
}

size_t book_text_search_scan_buffer(book_text_search_t *s, size_t chapter,
                                    const char *text, size_t text_len, const char *query) {
    if (!s || !text || !query || !query[0] || !text_len) return 0;
    size_t qlen = strlen(query);
    if (qlen == 0 || qlen > text_len) return 0;
    size_t added = 0;
    unsigned char first = fold_ascii((unsigned char)query[0]);
    for (size_t i = 0; i + qlen <= text_len; ) {
        if (fold_ascii((unsigned char)text[i]) == first) {
            size_t k = 1;
            while (k < qlen && fold_ascii((unsigned char)text[i + k]) == fold_ascii((unsigned char)query[k])) ++k;
            if (k == qlen) {
                if (s->count >= BOOK_TEXT_SEARCH_MAX_HITS) {
                    s->truncated = true;
                    break;
                }
                book_text_hit_t *hit = &s->hits[s->count++];
                hit->chapter = chapter;
                hit->offset = i;
                hit->match_len = qlen;
                build_snippet(text, text_len, i, qlen, hit->snippet, sizeof(hit->snippet));
                ++added;
                i += qlen;
                continue;
            }
        }
        ++i;
    }
    return added;
}
