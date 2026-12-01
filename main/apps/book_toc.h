/* SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 * 中文：阅读目录独立页面的布局、绘制与命中定义。
 * English: Layout, rendering and hit testing for the standalone reading directory.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "epdiy.h"

#define BOOK_TOC_ROWS 7
#define BOOK_TOC_BACK (-2)
#define BOOK_TOC_PREV (-3)
#define BOOK_TOC_NEXT (-4)
#define BOOK_TOC_SKIP_PREV (-5)
#define BOOK_TOC_SKIP_NEXT (-6)
#define BOOK_TOC_JUMP (-7)
#define BOOK_TOC_JUMP_CANCEL (-8)
#define BOOK_TOC_JUMP_CONFIRM (-9)
#define BOOK_TOC_JUMP_TRACK (-10)
#define BOOK_TOC_PAGE_JUMP (-11)
#define BOOK_TOC_JUMP_DEC (-12)
#define BOOK_TOC_JUMP_INC (-13)

typedef enum {
    BOOK_TOC_JUMP_MODE_PROGRESS = 0, ///< 跳到全书阅读进度 / Jump to whole-book reading progress
    BOOK_TOC_JUMP_MODE_TOC = 1,      ///< 跳到目录分页位置 / Jump to a TOC listing page
} book_toc_jump_mode_t;

int book_toc_pages(size_t chapters);
int book_toc_hit(uint16_t x, uint16_t y, int page, size_t chapters);
int book_toc_jump_hit(uint16_t x, uint16_t y);
int book_toc_jump_percent(uint16_t x);
int book_toc_page_from_percent(int percent, int pages);
EpdRect book_toc_row_rect(int row);
void book_toc_render(uint8_t *fb, const char *book_title, size_t chapters,
                     size_t current, int page, unsigned reading_percent,
                     const char *message);
void book_toc_render_jump(uint8_t *fb, book_toc_jump_mode_t mode,
                          size_t chapters, int percent,
                          const char *preview_label, const char *preview_title);

typedef enum { BOOK_TOC_CHAPTERS, BOOK_TOC_NOTES, BOOK_TOC_BOOKMARKS } book_toc_tab_t;
void book_toc_draw_tabs(uint8_t *fb, book_toc_tab_t tab);
int book_toc_tab_at(int x, int y);
