/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：有界离线书内全文搜索器，逐章扫描 UTF-8 正文并提取上下文摘要，不持有章节缓冲。
 * English: Bounded offline in-book text searcher; scans chapter UTF-8 buffers and extracts snippets without owning chapter memory.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BOOK_TEXT_SEARCH_MAX_HITS 64
#define BOOK_TEXT_SEARCH_SNIPPET_MAX 96

typedef struct {
    size_t chapter;                         ///< 命中章节索引 / Matching chapter index
    size_t offset;                          ///< 命中字节偏移 / Byte offset in chapter
    size_t match_len;                       ///< 命中字节长度 / Matched byte length
    char snippet[BOOK_TEXT_SEARCH_SNIPPET_MAX]; ///< 上下文摘要 / Surrounding UTF-8 snippet
} book_text_hit_t;

typedef struct {
    book_text_hit_t hits[BOOK_TEXT_SEARCH_MAX_HITS];
    size_t count;                           ///< 当前命中数 / Current hit count
    bool truncated;                         ///< 达到上限截断 / Reached max hit cap
} book_text_search_t;

/// 重置搜索结果。/ Reset search results.
void book_text_search_reset(book_text_search_t *s);
/// 在单章 UTF-8 正文中查找 query（ASCII 忽略大小写），追加命中直至上限；返回本调用新增命中数。
/// Scan one chapter's UTF-8 text for query (ASCII case-insensitive), appending hits up to cap.
size_t book_text_search_scan_buffer(book_text_search_t *s, size_t chapter,
                                    const char *text, size_t text_len, const char *query);
