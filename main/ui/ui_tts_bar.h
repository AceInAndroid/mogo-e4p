/* 中文：听书分层控制面板共享触摸和绘制区域。/ English: Share touch and paint bounds for the layered narration panel. */
#pragma once
#include "epdiy.h"

enum { UI_TTS_PLAY, UI_TTS_PREV, UI_TTS_NEXT, UI_TTS_SPEED, UI_TTS_VOICE,
       UI_TTS_TIMER, UI_TTS_ROUTE, UI_TTS_PAIR, UI_TTS_CLOSE, UI_TTS_HIDE, UI_TTS_COUNT };
EpdRect ui_tts_bar_cell(int width, int height, int item);
int ui_tts_bar_hit(int width, int height, int x, int y);
void ui_tts_bar_draw(uint8_t *fb, int width, int height, const char *status, const char *const *labels);
