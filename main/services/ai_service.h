/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：AI 阅读助手异步服务，单工作任务消费有界快照并按 PSRAM 限额缓存回答。
 * English: Async AI reading assistant service; one worker consumes bounded snapshots and caches replies within PSRAM limits.
 */
#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

#define AI_REPLY_MAX_BYTES 8192

typedef enum {
    AI_STATE_IDLE = 0,
    AI_STATE_CONNECTING,
    AI_STATE_THINKING,
    AI_STATE_READY,
    AI_STATE_ERROR,
} ai_state_t;

typedef struct {
    char book_title[96];
    char chapter_title[96];
    char context[1024]; ///< 本页文本或划词选区 / Current page text or selection
    char question[256]; ///< 快捷指令或用户输入问题 / Quick prompt or custom question
    bool is_selection;  ///< 是否为划词问书 / Whether triggered from selection
} ai_request_t;

typedef struct {
    ai_state_t state;
    esp_err_t error;
    unsigned sequence;
} ai_status_t;

/// 提交异步请求（拷贝有界快照后立即返回）。/ Start an async AI request after copying bounded inputs.
esp_err_t ai_service_start(const ai_request_t *req);
/// 轮询任务状态并清理已完成线程。/ Poll worker completion and clean up finished tasks.
void ai_service_poll(void);
/// 读取当前状态快照。/ Read current status snapshot.
ai_status_t ai_service_status(void);
/// 获取当前回答只读指针（仅在 READY 时非空）。/ Read-only reply pointer (valid when READY).
const char *ai_service_reply(void);
/// 取消进行中的请求并释放回答缓冲。/ Cancel active request and release reply buffer.
void ai_service_cancel(void);
