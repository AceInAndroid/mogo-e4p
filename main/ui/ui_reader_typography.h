/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：WeRead 风格紧凑排版主面板的纯绘制与命中几何；调用方持有设置与重排事务。
 * English: Pure painting and hit geometry for the compact WeRead-style typography sheet; callers own settings and reflow.
 */
#pragma once
#include "epdiy.h"
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    UI_TYPO_SIZE_DEC = 0,     ///< 字号减小 A- / Decrease font size
    UI_TYPO_SIZE_SLIDER,      ///< 字号滑块 / Font size slider
    UI_TYPO_SIZE_INC,         ///< 字号增大 A+ / Increase font size
    UI_TYPO_FONT_PICK,        ///< 阅读字体选择 / Reading font picker
    UI_TYPO_WEIGHT,           ///< 字重微调 / Stroke weight
    UI_TYPO_PRESET_COMPACT,   ///< 紧凑排版预设 / Compact layout preset
    UI_TYPO_PRESET_BALANCED,  ///< 适中排版预设 / Balanced layout preset
    UI_TYPO_PRESET_SPACIOUS,  ///< 宽松排版预设 / Spacious layout preset
    UI_TYPO_LINE_DEC,         ///< 行距减小 / Decrease line spacing
    UI_TYPO_LINE_INC,         ///< 行距增大 / Increase line spacing
    UI_TYPO_MARGIN_DEC,       ///< 边距减小 / Decrease side margin
    UI_TYPO_MARGIN_INC,       ///< 边距增大 / Increase side margin
    UI_TYPO_BOOK_FONTS,       ///< 书内字体开关 / Embedded book fonts toggle
    UI_TYPO_BOOK_STYLES,      ///< 书内样式开关 / In-book styles toggle
    UI_TYPO_ANTIALIAS,        ///< 抗锯齿开关 / Antialiasing toggle
    UI_TYPO_MORE_LAYOUT,      ///< 精细排版（段距/缩进/四向边距） / Advanced layout
    UI_TYPO_TITLE_STYLE,      ///< 标题样式 / Chapter heading style
    UI_TYPO_READING_LINE,     ///< 阅读线 / Reading guide line
    UI_TYPO_RESET_DEFAULT,    ///< 恢复默认排版 / Reset typography defaults
    UI_TYPO_CONTROL_COUNT
} ui_reader_typo_control_t;

typedef struct {
    int px;                    ///< 当前阅读字号 / Active reading size px
    const char *font_name;     ///< 当前阅读字体名 / Active reading font name
    const char *weight_label;  ///< 字重文案 / Weight display value
    int line_spacing;          ///< 行距百分比 110..150 / Line-height percent
    int margin_lr;             ///< 左右边距 px / Horizontal margin px
    int preset;                ///< 0紧凑 1适中 2宽松 -1自定义 / Preset index or -1 for custom
    bool book_fonts;           ///< 书内字体 / Embedded fonts
    bool book_styles;          ///< 书内样式 / Book styles
    bool antialias;            ///< 抗锯齿 / Antialias
} ui_reader_typo_values_t;

/// 排版主面板顶部 Y 坐标。/ Top Y coordinate of the typography sheet.
int ui_reader_typo_top(void);
/// 返回指定控件的绘制与命中矩形。/ Shared paint and hit rect for a typography control.
EpdRect ui_reader_typo_rect(ui_reader_typo_control_t control);
/// 命中测试；未命中返回 -1。/ Hit test; returns -1 when no control matches.
int ui_reader_typo_hit(int x, int y);
/// 将字号滑块横坐标映射为阅读字号 18..90（步进 2px）。/ Map slider X coordinate to font size 18..90 (2 px step).
int ui_reader_typo_size_from_x(int x);
/// 绘制排版主面板内部控件（调用方先画面板壳与左上返回）。/ Paint controls inside the sheet shell.
void ui_reader_typo_draw(uint8_t *fb, const ui_reader_typo_values_t *v);
