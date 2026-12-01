/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：自动翻页轻量悬浮控制条，仅在自动翻页期间轻点中心时浮出。
 * English: Lightweight auto-turn floating bar shown on center tap during auto-turn.
 */
#include "ui_auto_turn_bar.h"
#include "ui_kit.h"
#include <stdio.h>

EpdRect ui_auto_turn_bar_bounds(int width, int height) {
    int bar_w = width - 48;
    if (bar_w > 720) bar_w = 720;
    return (EpdRect){(width - bar_w) / 2, height - 156, bar_w, 124};
}

EpdRect ui_auto_turn_bar_cell(int width, int height, ui_auto_turn_item_t item) {
    EpdRect b = ui_auto_turn_bar_bounds(width, height);
    int y = b.y + 44, h = 66, pad = 12, gap = 10;
    int inner = b.width - 2 * pad;
    int w_toggle = inner * 22 / 100;
    int w_step = inner * 13 / 100;
    int w_label = inner * 16 / 100;
    int w_hide = inner * 15 / 100;
    int x = b.x + pad;
    switch (item) {
        case UI_AUTO_TURN_TOGGLE: return (EpdRect){x, y, w_toggle, h};
        case UI_AUTO_TURN_SLOWER: return (EpdRect){x + w_toggle + gap, y, w_step, h};
        case UI_AUTO_TURN_FASTER: return (EpdRect){x + w_toggle + gap + w_step + w_label, y, w_step, h};
        case UI_AUTO_TURN_HIDE:   return (EpdRect){x + w_toggle + 2 * gap + 2 * w_step + w_label, y, w_hide, h};
        case UI_AUTO_TURN_EXIT: {
            int ex = x + w_toggle + 3 * gap + 2 * w_step + w_label + w_hide;
            return (EpdRect){ex, y, b.x + b.width - pad - ex, h};
        }
        default: return (EpdRect){0};
    }
}

int ui_auto_turn_bar_hit(int width, int height, int x, int y) {
    for (int i = 0; i < UI_AUTO_TURN_COUNT; ++i)
        if (ui_rect_hit(ui_auto_turn_bar_cell(width, height, (ui_auto_turn_item_t)i), x, y)) return i;
    return -1;
}

void ui_auto_turn_bar_draw(uint8_t *fb, int width, int height, unsigned interval_s, bool paused) {
    EpdRect b = ui_auto_turn_bar_bounds(width, height);
    EpdRect shadow = {b.x + 2, b.y + 3, b.width, b.height};
    ui_fill_round_rect(fb, shadow, 20, 0xC8);
    ui_fill_round_rect(fb, b, 20, UI_GRAY_WHITE);
    ui_draw_control_frame(fb, b, 20, UI_GRAY_BLACK);
    ui_text_box(fb, (EpdRect){b.x + 16, b.y + 6, b.width - 32, 32}, 20,
                paused ? "自动翻页已暂停" : "自动翻页中 · 轻点左右可手动翻页", EPD_DRAW_ALIGN_CENTER, false);
    EpdRect toggle = ui_auto_turn_bar_cell(width, height, UI_AUTO_TURN_TOGGLE);
    ui_fill_round_rect(fb, toggle, 14, paused ? UI_GRAY_BLACK : 0xec);
    ui_draw_control_frame(fb, toggle, 14, UI_GRAY_BLACK);
    ui_text_box(fb, ui_inset_rect(toggle, 4), 22, paused ? "继续" : "暂停", EPD_DRAW_ALIGN_CENTER, paused);

    EpdRect slower = ui_auto_turn_bar_cell(width, height, UI_AUTO_TURN_SLOWER);
    EpdRect faster = ui_auto_turn_bar_cell(width, height, UI_AUTO_TURN_FASTER);
    ui_fill_round_rect(fb, slower, 14, 0xf0);
    ui_draw_control_frame(fb, slower, 14, 0x70);
    ui_text_box(fb, slower, 24, "慢", EPD_DRAW_ALIGN_CENTER, false);
    ui_fill_round_rect(fb, faster, 14, 0xf0);
    ui_draw_control_frame(fb, faster, 14, 0x70);
    ui_text_box(fb, faster, 24, "快", EPD_DRAW_ALIGN_CENTER, false);

    char val[16];
    snprintf(val, sizeof(val), "%us", interval_s);
    EpdRect mid = {slower.x + slower.width, slower.y, faster.x - (slower.x + slower.width), slower.height};
    ui_text_box(fb, mid, 23, val, EPD_DRAW_ALIGN_CENTER, false);

    EpdRect hide = ui_auto_turn_bar_cell(width, height, UI_AUTO_TURN_HIDE);
    ui_fill_round_rect(fb, hide, 14, 0xf0);
    ui_draw_control_frame(fb, hide, 14, 0x70);
    ui_text_box(fb, hide, 21, "收起", EPD_DRAW_ALIGN_CENTER, false);

    EpdRect exit_r = ui_auto_turn_bar_cell(width, height, UI_AUTO_TURN_EXIT);
    ui_fill_round_rect(fb, exit_r, 14, 0xf0);
    ui_draw_control_frame(fb, exit_r, 14, UI_GRAY_BLACK);
    ui_text_box(fb, exit_r, 21, "退出", EPD_DRAW_ALIGN_CENTER, false);
}
