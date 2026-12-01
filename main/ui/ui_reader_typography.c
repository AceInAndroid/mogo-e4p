/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：WeRead 风格紧凑排版主面板的纯绘制与命中几何；不推屏、不读写设置。
 * English: Pure painting and hit geometry for the WeRead-style typography sheet; no presentation or settings I/O.
 */
#include "ui_reader_typography.h"
#include "ui_kit.h"
#include <stdio.h>

enum { TYPO_TOP = 396 };

int ui_reader_typo_top(void) { return TYPO_TOP; }

EpdRect ui_reader_typo_rect(ui_reader_typo_control_t c) {
    const int y0 = TYPO_TOP + 104; // 字号行 / Font size row
    const int y1 = y0 + 104;       // 字体与字重 / Font & weight
    const int y2 = y1 + 104;       // 一键预设 / Presets
    const int y3 = y2 + 88;        // 行距与边距双列 / Line & margin steppers
    const int y4 = y3 + 106;       // 开关胶囊行 / Toggle pills
    const int y5 = y4 + 84;        // 高级入口行 / Advanced actions
    switch (c) {
        case UI_TYPO_SIZE_DEC:        return (EpdRect){36, y0, 92, 78};
        case UI_TYPO_SIZE_SLIDER:     return (EpdRect){140, y0, 404, 78};
        case UI_TYPO_SIZE_INC:        return (EpdRect){556, y0, 92, 78};
        case UI_TYPO_FONT_PICK:       return (EpdRect){36, y1, 396, 84};
        case UI_TYPO_WEIGHT:          return (EpdRect){448, y1, 200, 84};
        case UI_TYPO_PRESET_COMPACT:  return (EpdRect){36, y2, 194, 68};
        case UI_TYPO_PRESET_BALANCED: return (EpdRect){245, y2, 194, 68};
        case UI_TYPO_PRESET_SPACIOUS: return (EpdRect){454, y2, 194, 68};
        case UI_TYPO_LINE_DEC:        return (EpdRect){36, y3, 86, 84};
        case UI_TYPO_LINE_INC:        return (EpdRect){248, y3, 86, 84};
        case UI_TYPO_MARGIN_DEC:      return (EpdRect){350, y3, 86, 84};
        case UI_TYPO_MARGIN_INC:      return (EpdRect){562, y3, 86, 84};
        case UI_TYPO_BOOK_FONTS:      return (EpdRect){36, y4, 194, 66};
        case UI_TYPO_BOOK_STYLES:     return (EpdRect){245, y4, 194, 66};
        case UI_TYPO_ANTIALIAS:       return (EpdRect){454, y4, 194, 66};
        case UI_TYPO_MORE_LAYOUT:     return (EpdRect){36, y5, 144, 68};
        case UI_TYPO_TITLE_STYLE:     return (EpdRect){192, y5, 144, 68};
        case UI_TYPO_READING_LINE:    return (EpdRect){348, y5, 144, 68};
        case UI_TYPO_RESET_DEFAULT:   return (EpdRect){504, y5, 144, 68};
        default:                      return (EpdRect){0};
    }
}

int ui_reader_typo_hit(int x, int y) {
    for (int i = 0; i < UI_TYPO_CONTROL_COUNT; ++i)
        if (ui_rect_hit(ui_reader_typo_rect((ui_reader_typo_control_t)i), x, y)) return i;
    return -1;
}

int ui_reader_typo_size_from_x(int x) {
    EpdRect s = ui_reader_typo_rect(UI_TYPO_SIZE_SLIDER);
    int left = s.x + 24, span = s.width - 48;
    if (span <= 0) return 48;
    int pos = x - left;
    if (pos < 0) pos = 0;
    if (pos > span) pos = span;
    int px = 18 + (pos * (90 - 18) + span / 2) / span;
    px = (px / 2) * 2;
    if (px < 18) px = 18;
    if (px > 90) px = 90;
    return px;
}

static void draw_pill(uint8_t *fb, EpdRect r, const char *label, bool active, int px) {
    ui_fill_round_rect(fb, r, 16, active ? UI_GRAY_BLACK : 0xec);
    ui_draw_control_frame(fb, r, 16, active ? UI_GRAY_BLACK : 0x90);
    ui_text_box(fb, ui_inset_rect(r, 6), px, label, EPD_DRAW_ALIGN_CENTER, active);
}

static void draw_stepper(uint8_t *fb, EpdRect dec, EpdRect inc, const char *title, const char *val) {
    EpdRect shell = {dec.x, dec.y, inc.x + inc.width - dec.x, dec.height};
    ui_fill_round_rect(fb, shell, 16, 0xf2);
    ui_draw_control_frame(fb, shell, 16, 0x80);
    ui_text_box(fb, dec, 30, "－", EPD_DRAW_ALIGN_CENTER, false);
    ui_text_box(fb, inc, 30, "＋", EPD_DRAW_ALIGN_CENTER, false);
    EpdRect mid = {dec.x + dec.width, dec.y + 4, inc.x - (dec.x + dec.width), dec.height - 8};
    ui_text_box(fb, (EpdRect){mid.x, mid.y, mid.width, mid.height / 2}, 19, title, EPD_DRAW_ALIGN_CENTER, false);
    ui_text_box(fb, (EpdRect){mid.x, mid.y + mid.height / 2, mid.width, mid.height / 2}, 22, val, EPD_DRAW_ALIGN_CENTER, false);
}

void ui_reader_typo_draw(uint8_t *fb, const ui_reader_typo_values_t *v) {
    if (!fb || !v) return;
    // 1. 字号行：A- / 滑块 / A+ / Font size row
    draw_pill(fb, ui_reader_typo_rect(UI_TYPO_SIZE_DEC), "A-", false, 26);
    draw_pill(fb, ui_reader_typo_rect(UI_TYPO_SIZE_INC), "A+", false, 26);
    EpdRect sl = ui_reader_typo_rect(UI_TYPO_SIZE_SLIDER);
    int track_x = sl.x + 24, track_w = sl.width - 48, cy = sl.y + sl.height / 2;
    ui_fill_round_rect(fb, (EpdRect){track_x, cy - 3, track_w, 6}, 3, 0xb0);
    int clamped = v->px < 18 ? 18 : (v->px > 90 ? 90 : v->px);
    int fill_w = (clamped - 18) * track_w / (90 - 18);
    if (fill_w > 0) ui_fill_round_rect(fb, (EpdRect){track_x, cy - 3, fill_w, 6}, 3, UI_GRAY_BLACK);
    int knob_x = track_x + fill_w;
    epd_fill_circle(knob_x, cy, 24, UI_GRAY_WHITE, fb);
    epd_draw_circle(knob_x, cy, 24, UI_GRAY_BLACK, fb);
    char size_txt[8];
    snprintf(size_txt, sizeof(size_txt), "%d", clamped);
    ui_text_box(fb, (EpdRect){knob_x - 22, cy - 18, 44, 36}, 20, size_txt, EPD_DRAW_ALIGN_CENTER, false);

    // 2. 阅读字体与字重 / Font picker & stroke weight
    EpdRect font_card = ui_reader_typo_rect(UI_TYPO_FONT_PICK);
    ui_fill_round_rect(fb, font_card, 16, 0xf2);
    ui_draw_control_frame(fb, font_card, 16, 0x80);
    ui_text_box(fb, (EpdRect){font_card.x + 18, font_card.y + 8, font_card.width - 54, 30}, 19, "阅读字体", EPD_DRAW_ALIGN_LEFT, false);
    ui_text_box(fb, (EpdRect){font_card.x + 18, font_card.y + 40, font_card.width - 54, 36}, 24, v->font_name ? v->font_name : "默认", EPD_DRAW_ALIGN_LEFT, false);
    ui_draw_icon(fb, font_card.x + font_card.width - 24, font_card.y + font_card.height / 2, 24, UI_ICON_CHEVRON_RIGHT, 0x40);

    EpdRect wt_card = ui_reader_typo_rect(UI_TYPO_WEIGHT);
    ui_fill_round_rect(fb, wt_card, 16, 0xf2);
    ui_draw_control_frame(fb, wt_card, 16, 0x80);
    ui_text_box(fb, (EpdRect){wt_card.x + 16, wt_card.y + 8, wt_card.width - 48, 30}, 19, "字重", EPD_DRAW_ALIGN_LEFT, false);
    ui_text_box(fb, (EpdRect){wt_card.x + 16, wt_card.y + 40, wt_card.width - 48, 36}, 24, v->weight_label ? v->weight_label : "标准", EPD_DRAW_ALIGN_LEFT, false);
    ui_draw_icon(fb, wt_card.x + wt_card.width - 22, wt_card.y + wt_card.height / 2, 24, UI_ICON_CHEVRON_RIGHT, 0x40);

    // 3. 一键排版预设 / One-tap layout presets
    draw_pill(fb, ui_reader_typo_rect(UI_TYPO_PRESET_COMPACT), "紧凑排版", v->preset == 0, 23);
    draw_pill(fb, ui_reader_typo_rect(UI_TYPO_PRESET_BALANCED), "适中排版", v->preset == 1, 23);
    draw_pill(fb, ui_reader_typo_rect(UI_TYPO_PRESET_SPACIOUS), "宽松排版", v->preset == 2, 23);

    // 4. 双列行距与边距快调 / Dual line-spacing & margin steppers
    char line_val[16], marg_val[16];
    snprintf(line_val, sizeof(line_val), "%d%%", v->line_spacing);
    snprintf(marg_val, sizeof(marg_val), "%dpx", v->margin_lr);
    draw_stepper(fb, ui_reader_typo_rect(UI_TYPO_LINE_DEC), ui_reader_typo_rect(UI_TYPO_LINE_INC), "行距", line_val);
    draw_stepper(fb, ui_reader_typo_rect(UI_TYPO_MARGIN_DEC), ui_reader_typo_rect(UI_TYPO_MARGIN_INC), "边距", marg_val);

    // 5. 三个快捷开关胶囊 / Quick typography toggles
    draw_pill(fb, ui_reader_typo_rect(UI_TYPO_BOOK_FONTS), v->book_fonts ? "书内字体 · 开" : "书内字体 · 关", v->book_fonts, 20);
    draw_pill(fb, ui_reader_typo_rect(UI_TYPO_BOOK_STYLES), v->book_styles ? "书内样式 · 开" : "书内样式 · 关", v->book_styles, 20);
    draw_pill(fb, ui_reader_typo_rect(UI_TYPO_ANTIALIAS), v->antialias ? "抗锯齿 · 开" : "抗锯齿 · 关", v->antialias, 20);

    // 6. 高级排版入口与恢复默认 / Advanced actions & reset
    draw_pill(fb, ui_reader_typo_rect(UI_TYPO_MORE_LAYOUT), "精细排版", false, 21);
    draw_pill(fb, ui_reader_typo_rect(UI_TYPO_TITLE_STYLE), "标题样式", false, 21);
    draw_pill(fb, ui_reader_typo_rect(UI_TYPO_READING_LINE), "阅读线", false, 21);
    draw_pill(fb, ui_reader_typo_rect(UI_TYPO_RESET_DEFAULT), "恢复默认", false, 21);
}
