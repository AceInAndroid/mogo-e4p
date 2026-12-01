/* 中文：原生墨水屏阅读工具条与标注操作气泡。/ English: Native e-paper reader toolbar and annotation action bubbles. */
#include "ui_reader_chrome.h"
#include "ui_kit.h"

static int button_count(ui_reader_chrome_kind_t kind) {
    switch (kind) {
        case READER_CHROME_TOP: return 4;
        case READER_CHROME_ACTIONS: return 5;
        case READER_CHROME_STYLES: return 5;
        case READER_CHROME_NOTE: return 2;
    }
    return 0;
}

EpdRect ui_reader_chrome_bounds(ui_reader_chrome_kind_t kind, int width, int height, EpdRect anchor) {
    if (kind == READER_CHROME_TOP) return (EpdRect){0, 0, width, 88};
    if (kind == READER_CHROME_NOTE) return (EpdRect){24, height - 270, width - 48, 246};
    int bar_width = button_count(kind) * 124;
    if (bar_width > width - 24) bar_width = width - 24;
    int x = anchor.x + anchor.width / 2 - bar_width / 2;
    if (x < 12) x = 12;
    if (x + bar_width > width - 12) x = width - 12 - bar_width;
    int y = anchor.y - 82;
    if (y < 16) y = anchor.y + anchor.height + 10;
    if (y > height - 88) y = height - 88;
    return (EpdRect){x, y, bar_width, 72};
}

enum { BUBBLE_TIP_HEIGHT = 8 };

static EpdRect bubble_body(EpdRect bounds, EpdRect anchor) {
    if (bounds.y + bounds.height > anchor.y) bounds.y += BUBBLE_TIP_HEIGHT;
    bounds.height -= BUBBLE_TIP_HEIGHT;
    return bounds;
}

static EpdRect button(ui_reader_chrome_kind_t kind, EpdRect bounds, int index) {
    if (kind == READER_CHROME_TOP) {
        if (!index) return (EpdRect){12, 8, 72, 72};
        return (EpdRect){bounds.width - (4 - index) * 82 - 12, 8, 82, 72};
    }
    if (kind == READER_CHROME_NOTE) {
        return (EpdRect){bounds.x + bounds.width - (2 - index) * 116 - 18, bounds.y + bounds.height - 66, 110, 56};
    }
    int count = button_count(kind);
    int left = bounds.width * index / count;
    int right = bounds.width * (index + 1) / count;
    return (EpdRect){bounds.x + left, bounds.y + 2, right - left, bounds.height - 4};
}

int ui_reader_chrome_hit(ui_reader_chrome_kind_t kind, int width, int height, EpdRect anchor, int x, int y) {
    EpdRect bounds = ui_reader_chrome_bounds(kind, width, height, anchor);
    if (kind == READER_CHROME_ACTIONS || kind == READER_CHROME_STYLES)
        bounds = bubble_body(bounds, anchor);
    for (int i = 0; i < button_count(kind); ++i) if (ui_rect_hit(button(kind, bounds, i), x, y)) return i;
    return -1;
}

static void draw_bubble_tip(uint8_t *fb, EpdRect body, EpdRect anchor, bool below_body) {
    int x = anchor.x + anchor.width / 2;
    if (x < body.x + 24) x = body.x + 24;
    if (x > body.x + body.width - 24) x = body.x + body.width - 24;
    int base = below_body ? body.y + body.height : body.y - 1;
    int direction = below_body ? 1 : -1;
    for (int step = -2; step < BUBBLE_TIP_HEIGHT; ++step) {
        int y = base + direction * step;
        int half_width = 9 - step;
        if (step >= 0)
            ui_fill_rect_fast((EpdRect){x - half_width, y, 2 * half_width + 1, 1}, UI_GRAY_BLACK, fb);
        if (step < BUBBLE_TIP_HEIGHT - 2)
            ui_fill_rect_fast((EpdRect){x - half_width + 2, y, 2 * half_width - 3, 1}, UI_GRAY_WHITE, fb);
    }
}

void ui_reader_chrome_draw(uint8_t *fb, ui_reader_chrome_kind_t kind, int width, int height, EpdRect anchor,
                           const char *title, const char *note, bool saved) {
    static const char *const labels[][5] = {
        {0}, {"划线", "写笔记", "查词", "AI 问书", "从此听"},
        {"直线", "波浪线", "底纹", "写笔记", "删除"}, {"编辑", "删除"},
    };
    EpdRect bounds = ui_reader_chrome_bounds(kind, width, height, anchor);
    if (kind == READER_CHROME_TOP) {
        ui_icon_t icons[] = {UI_ICON_CHEVRON_LEFT, UI_ICON_SEARCH,
                            saved ? UI_ICON_BOOKMARK_CHECK : UI_ICON_BOOKMARK, UI_ICON_ELLIPSIS};
        ui_fill_rect_fast(bounds, UI_GRAY_WHITE, fb);
        ui_fill_rect_fast((EpdRect){bounds.x, bounds.y + bounds.height - 1, bounds.width, 1}, UI_GRAY_BLACK, fb);
        ui_text_box(fb, (EpdRect){96, 8, width - 366, 72}, 29, title, EPD_DRAW_ALIGN_LEFT, false);
        for (int i = 0; i < button_count(kind); ++i) {
            EpdRect rect = button(kind, bounds, i);
            int x = rect.x + rect.width / 2, y = rect.y + rect.height / 2;
            ui_draw_icon(fb, x, y, i == 1 ? 36 : 44, icons[i], UI_GRAY_BLACK);
        }
        return;
    }
    bool has_tip = kind == READER_CHROME_ACTIONS || kind == READER_CHROME_STYLES;
    EpdRect body = has_tip ? bubble_body(bounds, anchor) : bounds;
    ui_fill_round_rect(fb, body, 15, UI_GRAY_BLACK);
    ui_fill_round_rect(fb, ui_inset_rect(body, 2), 13, UI_GRAY_WHITE);
    if (has_tip) draw_bubble_tip(fb, body, anchor, body.y == bounds.y);
    if (kind == READER_CHROME_NOTE) {
        ui_text_box(fb, (EpdRect){bounds.x + 20, bounds.y + 12, bounds.width - 40, 58}, 24, title, EPD_DRAW_ALIGN_LEFT, false);
        ui_text_box(fb, (EpdRect){bounds.x + 20, bounds.y + 75, bounds.width - 40, 90}, 28, note, EPD_DRAW_ALIGN_LEFT, false);
    }
    for (int i = 0; i < button_count(kind); ++i) {
        if (kind == READER_CHROME_STYLES && i == 4 && !saved) continue;
        ui_text_box(fb, ui_inset_rect(button(kind, body, i), 4), 22, labels[kind][i], EPD_DRAW_ALIGN_CENTER, false);
    }
}

/* ---- 底部浮动胶囊行 / Floating action pills above the bottom bar ---- */
EpdRect ui_reader_floating_bounds(int width, int bar_top) {
    const int pill_h = 64, gap = 16;
    return (EpdRect){0, bar_top - gap - pill_h, width, pill_h + 6};
}

EpdRect ui_reader_floating_pill(int width, int bar_top, ui_reader_float_t item) {
    const int pill_h = 64, gap = 12, margin = 24;
    const int y = bar_top - 16 - pill_h;
    const int tts_w = 124, ai_w = 132, orient_w = 104, ret_w = 156;
    switch (item) {
        case READER_FLOAT_RETURN:
            return (EpdRect){margin, y, ret_w, pill_h};
        case READER_FLOAT_TTS:
            return (EpdRect){width - margin - tts_w, y, tts_w, pill_h};
        case READER_FLOAT_AI:
            return (EpdRect){width - margin - tts_w - gap - ai_w, y, ai_w, pill_h};
        case READER_FLOAT_ORIENT:
            return (EpdRect){width - margin - tts_w - gap - ai_w - gap - orient_w, y, orient_w, pill_h};
        default:
            return (EpdRect){0};
    }
}

int ui_reader_floating_hit(int width, int bar_top, bool has_return, int x, int y) {
    for (int i = 0; i < READER_FLOAT_COUNT; ++i) {
        if (i == READER_FLOAT_RETURN && !has_return) continue;
        if (ui_rect_hit(ui_reader_floating_pill(width, bar_top, (ui_reader_float_t)i), x, y)) return i;
    }
    return -1;
}

void ui_reader_floating_draw(uint8_t *fb, int width, int bar_top, bool has_return, bool landscape, bool tts_active) {
    const char *labels[READER_FLOAT_COUNT] = {
        "← 返回原位",
        landscape ? "竖屏" : "横屏",
        "AI 问书",
        tts_active ? "朗读中" : "听书",
    };
    for (int i = 0; i < READER_FLOAT_COUNT; ++i) {
        if (i == READER_FLOAT_RETURN && !has_return) continue;
        EpdRect r = ui_reader_floating_pill(width, bar_top, (ui_reader_float_t)i);
        bool active = (i == READER_FLOAT_TTS && tts_active);
        EpdRect shadow = {r.x + 2, r.y + 3, r.width, r.height};
        ui_fill_round_rect(fb, shadow, 32, 0xC8);
        ui_fill_round_rect(fb, r, 32, active ? UI_GRAY_BLACK : UI_GRAY_WHITE);
        ui_draw_round_rect(fb, r, 32, UI_GRAY_BLACK);
        ui_text_box(fb, ui_inset_rect(r, 6), 22, labels[i], EPD_DRAW_ALIGN_CENTER, active);
    }
}
