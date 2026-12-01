/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：自动翻页轻量悬浮控制条的纯绘制与命中几何；自适应横竖屏。
 * English: Pure painting and hit geometry for the lightweight auto-turn floating bar; adapts to orientation.
 */
#pragma once
#include "epdiy.h"
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    UI_AUTO_TURN_TOGGLE = 0, ///< 暂停 / 继续 / Pause or resume
    UI_AUTO_TURN_SLOWER = 1, ///< 变慢（增加间隔） / Slower (longer interval)
    UI_AUTO_TURN_FASTER = 2, ///< 变快（缩短间隔） / Faster (shorter interval)
    UI_AUTO_TURN_HIDE   = 3, ///< 收起悬浮条（继续自动翻页） / Hide bar while keeping auto-turn
    UI_AUTO_TURN_EXIT   = 4, ///< 退出自动翻页 / Stop auto-turn
    UI_AUTO_TURN_COUNT
} ui_auto_turn_item_t;

EpdRect ui_auto_turn_bar_bounds(int width, int height);
EpdRect ui_auto_turn_bar_cell(int width, int height, ui_auto_turn_item_t item);
int ui_auto_turn_bar_hit(int width, int height, int x, int y);
void ui_auto_turn_bar_draw(uint8_t *fb, int width, int height, unsigned interval_s, bool paused);
