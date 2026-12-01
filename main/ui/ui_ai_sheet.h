/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：AI 阅读助手墨水屏卡片纯绘制、分页与命中几何；调用方持有请求状态与回调。
 * English: Pure painting, pagination and hit geometry for the AI reading assistant e-ink sheet.
 */
#pragma once
#include "epdiy.h"
#include <stdbool.h>
#include <stddef.h>

typedef enum {
    UI_AI_VIEW_MENU = 0,    ///< 快捷指令入口态 / Quick prompt menu
    UI_AI_VIEW_LOADING = 1, ///< 连接/思考中 / Connecting or thinking
    UI_AI_VIEW_ANSWER = 2,  ///< 分页回答态 / Paginated answer card
    UI_AI_VIEW_ERROR = 3,   ///< 错误提示态 / Error view
} ui_ai_view_t;

typedef enum {
    UI_AI_ACT_CLOSE = 0,
    UI_AI_ACT_PROMPT_0,
    UI_AI_ACT_PROMPT_1,
    UI_AI_ACT_PROMPT_2,
    UI_AI_ACT_PROMPT_ASK,   ///< 自由提问 / Custom question
    UI_AI_ACT_CANCEL,       ///< 取消请求 / Cancel in-flight request
    UI_AI_ACT_PREV_PAGE,    ///< 回答上一页 / Previous answer page
    UI_AI_ACT_NEXT_PAGE,    ///< 回答下一页 / Next answer page
    UI_AI_ACT_SAVE_NOTE,    ///< 一键存为本书笔记 / Save reply as book note
    UI_AI_ACT_FOLLOWUP,     ///< 追问 / Follow-up question
    UI_AI_ACT_RETRY,        ///< 重试 / Retry request
    UI_AI_ACT_COUNT
} ui_ai_action_t;

EpdRect ui_ai_sheet_bounds(int width, int height, ui_ai_view_t view);
int ui_ai_sheet_hit(int width, int height, ui_ai_view_t view, int page, int pages, int x, int y);
/// 按字符字节上限将回答划分为墨水屏阅读页，返回总页数（>=1），并输出当前页切片 [start, len]。
/// Paginate UTF-8 reply text for e-ink reading; returns page count (>=1) and slice [start, len].
int ui_ai_sheet_paginate(const char *reply, int page, size_t *out_start, size_t *out_len);
void ui_ai_sheet_draw(uint8_t *fb, int width, int height, ui_ai_view_t view, bool is_selection,
                      const char *context_label, const char *status_or_reply, int page, int pages, bool saved_note);
