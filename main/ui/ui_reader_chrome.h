/* 中文：阅读工具、浮动胶囊和选区气泡共用绘制与命中几何。/ English: Shared paint and hit geometry for reader tools, floating pills and selection bubbles. */
#pragma once
#include "epdiy.h"
#include <stdbool.h>

typedef enum {
    READER_CHROME_TOP, READER_CHROME_ACTIONS, READER_CHROME_STYLES, READER_CHROME_NOTE,
} ui_reader_chrome_kind_t;
typedef enum {
    READER_FLOAT_RETURN = 0, ///< 左侧返回跳转前位置 / Left jump-back pill
    READER_FLOAT_ORIENT = 1, ///< 横竖屏快捷切换 / Orientation quick toggle
    READER_FLOAT_AI = 2,     ///< AI 问书入口 / AI reading assistant entry
    READER_FLOAT_TTS = 3,    ///< 听书入口 / TTS narration entry
    READER_FLOAT_COUNT
} ui_reader_float_t;
/// 绘制覆盖条的位置。/ Bounds painted by an overlay bar.
EpdRect ui_reader_chrome_bounds(ui_reader_chrome_kind_t kind, int width, int height, EpdRect anchor);
int ui_reader_chrome_hit(ui_reader_chrome_kind_t kind, int width, int height, EpdRect anchor, int x, int y);
void ui_reader_chrome_draw(uint8_t *fb, ui_reader_chrome_kind_t kind, int width, int height, EpdRect anchor,
                           const char *title, const char *note, bool saved);
/// 底部工具栏上方浮动胶囊行：has_return 控制左侧「返回原位」，landscape/tts_active 控制右组文案与高亮。
/// Floating pill row above the bottom bar: has_return shows jump-back; landscape/tts_active style the right pills.
EpdRect ui_reader_floating_bounds(int width, int bar_top);
EpdRect ui_reader_floating_pill(int width, int bar_top, ui_reader_float_t item);
int ui_reader_floating_hit(int width, int bar_top, bool has_return, int x, int y);
void ui_reader_floating_draw(uint8_t *fb, int width, int bar_top, bool has_return, bool landscape, bool tts_active);
