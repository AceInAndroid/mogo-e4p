/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：AI 阅读助手 HTTPS 接口配置与 OpenAI 兼容 /v1/chat/completions 客户端。
 * English: AI reading assistant HTTPS configuration and OpenAI-compatible /v1/chat/completions client.
 */
#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char base_url[225];
    char api_key[257];
    char model[65];
} ai_config_t;

void ai_config_clear(void *data, size_t length);
esp_err_t ai_config_load(ai_config_t *out);
esp_err_t ai_config_save_json(const char *body, size_t length);
/// 解析 OpenAI chat completions 响应中的 choices[0].message.content。/ Extract choices[0].message.content from JSON.
esp_err_t ai_http_parse_reply(const char *json_body, size_t length, char *out_reply, size_t out_cap);
/// 发起一次 HTTPS 问答请求；遵循原子取消与有界缓冲上限。/ Execute one HTTPS chat request with cancellation and bounded buffer.
esp_err_t ai_http_chat(const ai_config_t *config, const char *system_prompt, const char *user_prompt,
                       char *out_reply, size_t out_cap, bool (*cancelled)(void));
