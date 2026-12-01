/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：书内全文搜索结果页绘制与命中测试，自适应逻辑宽。
 * English: In-book full-text search results painting and hit testing, adapting to logical width.
 */
#include "ui_reader_search.h"
#include "ui_kit.h"
#include <stdio.h>

static EpdRect back_rect(void) { return (EpdRect){20, 20, 88, 72}; }
EpdRect ui_reader_search_input_rect(int width) { return (EpdRect){116, 20, width - 236, 72}; }
static EpdRect clear_rect(int width) { return (EpdRect){width - 108, 20, 88, 72}; }
static EpdRect row_rect(int width, int row) { return (EpdRect){28, 168 + row * 144, width - 56, 132}; }
static EpdRect pager_rect(int width, int height, bool next) {
    return (EpdRect){next ? width - 148 : 28, height - 88, 120, 64};
}

int ui_reader_search_hit(int width, int height, int x, int y, size_t visible_rows, int page, int pages) {
    if (ui_rect_hit(back_rect(), x, y)) return UI_SEARCH_BACK;
    if (ui_rect_hit(ui_reader_search_input_rect(width), x, y)) return UI_SEARCH_INPUT;
    if (ui_rect_hit(clear_rect(width), x, y)) return UI_SEARCH_CLEAR;
    if (pages > 1) {
        if (page > 0 && ui_rect_hit(pager_rect(width, height, false), x, y)) return UI_SEARCH_PREV_PAGE;
        if (page + 1 < pages && ui_rect_hit(pager_rect(width, height, true), x, y)) return UI_SEARCH_NEXT_PAGE;
    }
    for (size_t i = 0; i < visible_rows && i < UI_READER_SEARCH_ROWS; ++i)
        if (ui_rect_hit(row_rect(width, (int)i), x, y)) return (int)i;
    return -1;
}

void ui_reader_search_draw(uint8_t *fb, int width, int height, const char *query, bool scanning,
                           const book_text_hit_t *hits, const char *const *chapter_names,
                           size_t total_hits, bool truncated, int page, int pages) {
    ui_fill_rect_fast((EpdRect){0, 0, width, height}, UI_GRAY_WHITE, fb);
    EpdRect back = back_rect();
    ui_draw_icon(fb, back.x + back.width / 2, back.y + back.height / 2, 36, UI_ICON_CHEVRON_LEFT, UI_GRAY_BLACK);
    EpdRect inp = ui_reader_search_input_rect(width);
    ui_fill_round_rect(fb, inp, 16, 0xf2);
    ui_draw_control_frame(fb, inp, 16, UI_GRAY_BLACK);
    ui_text_box(fb, ui_inset_rect(inp, 14), 24, (query && query[0]) ? query : "输入书内关键词…", EPD_DRAW_ALIGN_LEFT, false);
    EpdRect clr = clear_rect(width);
    ui_text_box(fb, clr, 22, (query && query[0]) ? "清空" : "搜索", EPD_DRAW_ALIGN_CENTER, false);

    char status[80];
    if (scanning) snprintf(status, sizeof(status), "正在搜索全书… 已找到 %u 条", (unsigned)total_hits);
    else if (!query || !query[0]) snprintf(status, sizeof(status), "点上方输入框输入关键词查找本书内容");
    else if (!total_hits) snprintf(status, sizeof(status), "未找到与“%s”相关的内容", query);
    else snprintf(status, sizeof(status), "共找到 %u 条结果%s", (unsigned)total_hits, truncated ? "（仅展示前 64 条）" : "");
    ui_text_box(fb, (EpdRect){28, 108, width - 56, 44}, 21, status, EPD_DRAW_ALIGN_LEFT, false);
    ui_hairline(fb, 156, 28, width - 56, 0xa0);

    size_t start = (size_t)page * UI_READER_SEARCH_ROWS;
    for (int i = 0; i < UI_READER_SEARCH_ROWS && start + (size_t)i < total_hits; ++i) {
        size_t idx = start + (size_t)i;
        EpdRect r = row_rect(width, i);
        ui_fill_round_rect(fb, r, 14, 0xf6);
        ui_draw_control_frame(fb, r, 14, 0x90);
        const char *cname = (chapter_names && chapter_names[i] && chapter_names[i][0]) ? chapter_names[i] : "正文";
        ui_text_box(fb, (EpdRect){r.x + 16, r.y + 10, r.width - 32, 34}, 20, cname, EPD_DRAW_ALIGN_LEFT, false);
        ui_text_box(fb, (EpdRect){r.x + 16, r.y + 48, r.width - 32, 74}, 23, hits[idx].snippet, EPD_DRAW_ALIGN_LEFT, false);
    }
    if (pages > 1) {
        if (page > 0) {
            EpdRect p = pager_rect(width, height, false);
            ui_fill_round_rect(fb, p, 14, 0xf0);
            ui_draw_control_frame(fb, p, 14, 0x70);
            ui_text_box(fb, p, 22, "上一页", EPD_DRAW_ALIGN_CENTER, false);
        }
        if (page + 1 < pages) {
            EpdRect n = pager_rect(width, height, true);
            ui_fill_round_rect(fb, n, 14, 0xf0);
            ui_draw_control_frame(fb, n, 14, 0x70);
            ui_text_box(fb, n, 22, "下一页", EPD_DRAW_ALIGN_CENTER, false);
        }
        char pg[32];
        snprintf(pg, sizeof(pg), "%d / %d", page + 1, pages);
        ui_text_box(fb, (EpdRect){160, height - 88, width - 320, 64}, 22, pg, EPD_DRAW_ALIGN_CENTER, false);
    }
}
