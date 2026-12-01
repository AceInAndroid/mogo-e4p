/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：AI 阅读助手卡片绘制与墨水屏分页实现，适配横竖屏。
 * English: AI reading assistant sheet drawing and e-ink pagination, orientation-aware.
 */
#include "ui_ai_sheet.h"
#include "ui_kit.h"
#include <stdio.h>
#include <string.h>

EpdRect ui_ai_sheet_bounds(int width, int height, ui_ai_view_t view) {
    int h = (view == UI_AI_VIEW_ANSWER) ? (height * 60 / 100) : 440;
    if (h < 360) h = 360;
    if (h > height - 60) h = height - 60;
    return (EpdRect){0, height - h, width, h};
}

static EpdRect close_rect(EpdRect b) { return (EpdRect){b.x + b.width - 104, b.y + 14, 84, 52}; }

static EpdRect prompt_rect(EpdRect b, int idx) {
    int margin = 28, gap = 16;
    int col_w = (b.width - 2 * margin - gap) / 2;
    int row_h = 96;
    int y0 = b.y + 160;
    return (EpdRect){b.x + margin + (idx % 2) * (col_w + gap), y0 + (idx / 2) * (row_h + gap), col_w, row_h};
}

static EpdRect answer_pager_rect(EpdRect b, bool next) {
    int y = b.y + b.height - 146;
    return (EpdRect){next ? b.x + b.width - 148 : b.x + 28, y, 120, 54};
}

static EpdRect answer_action_rect(EpdRect b, int idx) {
    int margin = 24, gap = 10;
    int w = (b.width - 2 * margin - 3 * gap) / 4;
    return (EpdRect){b.x + margin + idx * (w + gap), b.y + b.height - 78, w, 60};
}

int ui_ai_sheet_hit(int width, int height, ui_ai_view_t view, int page, int pages, int x, int y) {
    EpdRect b = ui_ai_sheet_bounds(width, height, view);
    if (y < b.y) return UI_AI_ACT_CLOSE;
    if (ui_rect_hit(close_rect(b), x, y)) return UI_AI_ACT_CLOSE;
    if (view == UI_AI_VIEW_MENU) {
        for (int i = 0; i < 4; ++i)
            if (ui_rect_hit(prompt_rect(b, i), x, y))
                return i == 3 ? UI_AI_ACT_PROMPT_ASK : (UI_AI_ACT_PROMPT_0 + i);
        return -1;
    }
    if (view == UI_AI_VIEW_LOADING) {
        EpdRect cancel = {b.x + b.width / 2 - 96, b.y + b.height - 96, 192, 64};
        if (ui_rect_hit(cancel, x, y)) return UI_AI_ACT_CANCEL;
        return -1;
    }
    if (view == UI_AI_VIEW_ERROR) {
        EpdRect retry = {b.x + b.width / 2 - 96, b.y + b.height - 96, 192, 64};
        if (ui_rect_hit(retry, x, y)) return UI_AI_ACT_RETRY;
        return -1;
    }
    if (pages > 1) {
        if (page > 0 && ui_rect_hit(answer_pager_rect(b, false), x, y)) return UI_AI_ACT_PREV_PAGE;
        if (page + 1 < pages && ui_rect_hit(answer_pager_rect(b, true), x, y)) return UI_AI_ACT_NEXT_PAGE;
    }
    static const ui_ai_action_t acts[4] = {UI_AI_ACT_SAVE_NOTE, UI_AI_ACT_FOLLOWUP, UI_AI_ACT_RETRY, UI_AI_ACT_CLOSE};
    for (int i = 0; i < 4; ++i)
        if (ui_rect_hit(answer_action_rect(b, i), x, y)) return acts[i];
    return -1;
}

int ui_ai_sheet_paginate(const char *reply, int page, size_t *out_start, size_t *out_len) {
    if (out_start) *out_start = 0;
    if (out_len) *out_len = 0;
    if (!reply || !reply[0]) return 1;
    const size_t total = strlen(reply);
    const size_t chunk = 360; // 约 120 汉字/页，适配 4.7 寸墨水屏无滚动舒适阅读 / ~120 Han chars per page
    int pages = 0;
    size_t pos = 0;
    while (pos < total) {
        size_t end = pos + chunk;
        if (end >= total) {
            end = total;
        } else {
            while (end > pos && ((unsigned char)reply[end] & 0xc0u) == 0x80u) --end;
            // 优先在换行或句号处断开，提升阅读观感 / Prefer breaking at newline or sentence end
            size_t scan = end;
            while (scan > pos + chunk / 2) {
                if (reply[scan - 1] == '\n') { end = scan; break; }
                --scan;
            }
        }
        if (pages == page) {
            if (out_start) *out_start = pos;
            if (out_len) *out_len = end - pos;
        }
        pos = end;
        ++pages;
    }
    return pages > 0 ? pages : 1;
}

void ui_ai_sheet_draw(uint8_t *fb, int width, int height, ui_ai_view_t view, bool is_selection,
                      const char *context_label, const char *status_or_reply, int page, int pages, bool saved_note) {
    EpdRect b = ui_ai_sheet_bounds(width, height, view);
    ui_fill_rect_fast(b, UI_GRAY_WHITE, fb);
    ui_draw_separator(fb, b.y, 0, width, UI_GRAY_BLACK);
    ui_text_box(fb, (EpdRect){28, b.y + 14, width - 140, 52}, 28,
                is_selection ? "AI 问书 · 选区伴读" : "AI 阅读助手", EPD_DRAW_ALIGN_LEFT, false);
    EpdRect cls = close_rect(b);
    ui_fill_round_rect(fb, cls, 14, 0xf0);
    ui_draw_control_frame(fb, cls, 14, 0x70);
    ui_text_box(fb, cls, 21, "关闭", EPD_DRAW_ALIGN_CENTER, false);
    if (context_label && context_label[0]) {
        ui_fill_round_rect(fb, (EpdRect){28, b.y + 76, width - 56, 58}, 12, 0xf2);
        ui_text_box(fb, (EpdRect){40, b.y + 82, width - 80, 46}, 20, context_label, EPD_DRAW_ALIGN_LEFT, false);
    }
    if (view == UI_AI_VIEW_MENU) {
        static const char *const page_prompts[4] = {"总结本页", "梳理脉络", "核心概念", "自由提问"};
        static const char *const sel_prompts[4] = {"解释这段", "通俗举例", "背景延伸", "自由提问"};
        const char *const *prompts = is_selection ? sel_prompts : page_prompts;
        for (int i = 0; i < 4; ++i) {
            EpdRect r = prompt_rect(b, i);
            bool primary = (i == 0);
            ui_fill_round_rect(fb, r, 16, primary ? UI_GRAY_BLACK : 0xf2);
            ui_draw_control_frame(fb, r, 16, primary ? UI_GRAY_BLACK : 0x70);
            ui_text_box(fb, ui_inset_rect(r, 8), 25, prompts[i], EPD_DRAW_ALIGN_CENTER, primary);
        }
        return;
    }
    if (view == UI_AI_VIEW_LOADING || view == UI_AI_VIEW_ERROR) {
        ui_text_box(fb, (EpdRect){36, b.y + 170, width - 72, 120}, 24,
                    status_or_reply ? status_or_reply : "正在处理…", EPD_DRAW_ALIGN_CENTER, false);
        EpdRect btn = {b.x + b.width / 2 - 96, b.y + b.height - 96, 192, 64};
        ui_fill_round_rect(fb, btn, 16, view == UI_AI_VIEW_ERROR ? UI_GRAY_BLACK : 0xf0);
        ui_draw_control_frame(fb, btn, 16, UI_GRAY_BLACK);
        ui_text_box(fb, btn, 23, view == UI_AI_VIEW_ERROR ? "重试" : "取消", EPD_DRAW_ALIGN_CENTER, view == UI_AI_VIEW_ERROR);
        return;
    }
    // 分页回答正文 / Paginated answer body
    size_t start = 0, len = 0;
    (void)ui_ai_sheet_paginate(status_or_reply, page, &start, &len);
    char slice[512];
    if (len >= sizeof(slice)) len = sizeof(slice) - 1;
    if (status_or_reply && len) memcpy(slice, status_or_reply + start, len);
    slice[len] = 0;
    EpdRect text_area = {28, b.y + 148, width - 56, b.height - 308};
    ui_text_box(fb, text_area, 23, slice, EPD_DRAW_ALIGN_LEFT, false);
    if (pages > 1) {
        if (page > 0) {
            EpdRect p = answer_pager_rect(b, false);
            ui_fill_round_rect(fb, p, 12, 0xf0);
            ui_draw_control_frame(fb, p, 12, 0x70);
            ui_text_box(fb, p, 20, "‹ 上一页", EPD_DRAW_ALIGN_CENTER, false);
        }
        if (page + 1 < pages) {
            EpdRect n = answer_pager_rect(b, true);
            ui_fill_round_rect(fb, n, 12, 0xf0);
            ui_draw_control_frame(fb, n, 12, 0x70);
            ui_text_box(fb, n, 20, "下一页 ›", EPD_DRAW_ALIGN_CENTER, false);
        }
        char pg[32];
        snprintf(pg, sizeof(pg), "%d / %d", page + 1, pages);
        ui_text_box(fb, (EpdRect){160, b.y + b.height - 146, width - 320, 54}, 21, pg, EPD_DRAW_ALIGN_CENTER, false);
    }
    const char *acts[4] = {saved_note ? "已存笔记" : "存为笔记", "追问", "重试", "关闭"};
    for (int i = 0; i < 4; ++i) {
        EpdRect r = answer_action_rect(b, i);
        bool primary = (i == 0 && !saved_note);
        ui_fill_round_rect(fb, r, 14, primary ? UI_GRAY_BLACK : 0xf0);
        ui_draw_control_frame(fb, r, 14, primary ? UI_GRAY_BLACK : 0x70);
        ui_text_box(fb, ui_inset_rect(r, 4), 21, acts[i], EPD_DRAW_ALIGN_CENTER, primary);
    }
}
