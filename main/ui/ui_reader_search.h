/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：书内全文搜索面板的纯绘制与命中几何；调用方持有搜索状态与键盘。
 * English: Pure painting and hit geometry for the in-book search sheet; callers own search state and keyboard.
 */
#pragma once
#include "epdiy.h"
#include "../book/book_text_search.h"
#include <stdbool.h>
#include <stddef.h>

#define UI_READER_SEARCH_ROWS 5

typedef enum {
    UI_SEARCH_BACK = -2,
    UI_SEARCH_INPUT = -3,
    UI_SEARCH_CLEAR = -4,
    UI_SEARCH_PREV_PAGE = -5,
    UI_SEARCH_NEXT_PAGE = -6,
} ui_reader_search_action_t;

EpdRect ui_reader_search_input_rect(int width);
int ui_reader_search_hit(int width, int height, int x, int y, size_t visible_rows, int page, int pages);
void ui_reader_search_draw(uint8_t *fb, int width, int height, const char *query, bool scanning,
                           const book_text_hit_t *hits, const char *const *chapter_names,
                           size_t total_hits, bool truncated, int page, int pages);
