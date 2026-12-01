/* 中文：听书分层控制面板（状态与收起/退出 + 大主控 + 参数胶囊），适配横竖屏。
 * English: Layered narration control panel (status/hide/exit + primary transport + parameter pills), orientation-aware. */
#include "ui_tts_bar.h"
#include "ui_kit.h"

enum { TTS_PANEL_H = 336 };

EpdRect ui_tts_bar_cell(int width, int height, int item) {
    if (item < 0 || item >= UI_TTS_COUNT) return (EpdRect){0};
    int top = height - TTS_PANEL_H;
    int margin = 24, inner = width - 2 * margin;
    // 顶行右侧：收起（后台继续朗读）与退出（停止朗读）
    // Top-right actions: Hide (keep background playback) and Exit (stop playback).
    if (item == UI_TTS_HIDE)  return (EpdRect){width - margin - 188, top + 14, 88, 52};
    if (item == UI_TTS_CLOSE) return (EpdRect){width - margin - 92,  top + 14, 92, 52};
    // 主控行：上一句 | 播放/暂停（宽大主按钮） | 下一句
    // Primary transport row: Prev | Play/Pause (wide primary) | Next.
    int y_main = top + 84, h_main = 84;
    if (item == UI_TTS_PREV) return (EpdRect){margin, y_main, inner * 27 / 100, h_main};
    if (item == UI_TTS_PLAY) return (EpdRect){margin + inner * 29 / 100, y_main, inner * 42 / 100, h_main};
    if (item == UI_TTS_NEXT) return (EpdRect){margin + inner * 73 / 100, y_main, inner - inner * 73 / 100, h_main};
    // 参数行（两排紧凑胶囊）：排1 语速 / 音色 / 定时；排2 输出路由 / 配对耳机
    // Parameter rows: Row 1 Speed / Voice / Timer; Row 2 Route / Pair headset.
    int y_p1 = top + 184, h_p = 62;
    if (item == UI_TTS_SPEED || item == UI_TTS_VOICE || item == UI_TTS_TIMER) {
        int idx = item - UI_TTS_SPEED;
        int x0 = margin + inner * idx / 3;
        int x1 = margin + inner * (idx + 1) / 3;
        return (EpdRect){x0 + (idx ? 4 : 0), y_p1, x1 - x0 - (idx == 2 ? 4 : 8), h_p};
    }
    int y_p2 = top + 258;
    if (item == UI_TTS_ROUTE) return (EpdRect){margin, y_p2, inner / 2 - 6, h_p};
    if (item == UI_TTS_PAIR)  return (EpdRect){margin + inner / 2 + 6, y_p2, inner - inner / 2 - 6, h_p};
    return (EpdRect){0};
}

int ui_tts_bar_hit(int width, int height, int x, int y) {
    for (int item = 0; item < UI_TTS_COUNT; ++item)
        if (ui_rect_hit(ui_tts_bar_cell(width, height, item), x, y)) return item;
    return -1;
}

void ui_tts_bar_draw(uint8_t *fb, int width, int height, const char *status, const char *const *labels) {
    int top = height - TTS_PANEL_H;
    ui_fill_rect_fast((EpdRect){0, top, width, TTS_PANEL_H}, UI_GRAY_WHITE, fb);
    ui_draw_separator(fb, top, 0, width, UI_GRAY_BLACK);
    ui_text_box(fb, (EpdRect){24, top + 14, width - 236, 52}, 23, status, EPD_DRAW_ALIGN_LEFT, false);
    for (int item = 0; item < UI_TTS_COUNT; ++item) {
        EpdRect cell = ui_tts_bar_cell(width, height, item);
        bool primary = (item == UI_TTS_PLAY);
        const char *text = (item == UI_TTS_HIDE) ? "收起" : labels[item];
        ui_fill_round_rect(fb, cell, primary ? 20 : 12, primary ? UI_GRAY_BLACK : 0xf2);
        ui_draw_round_rect(fb, cell, primary ? 20 : 12, primary ? UI_GRAY_BLACK : 0x70);
        ui_text_box(fb, ui_inset_rect(cell, 4), primary ? 27 : 21, text ? text : "", EPD_DRAW_ALIGN_CENTER, primary);
    }
}
