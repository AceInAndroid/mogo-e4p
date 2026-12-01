/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：AI 阅读助手后台任务管理，复刻 TTS 的网络租约与安全取消模式。
 * English: AI assistant background worker mirroring TTS network leases and safe cancellation.
 */
#include "ai_service.h"
#include "ai_http_client.h"
#include "esp_heap_caps.h"
#include "network_service.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    _Atomic int state;
    _Atomic bool running;
    _Atomic bool cancel;
    _Atomic esp_err_t error;
    unsigned sequence;
    ai_config_t config;
    ai_request_t request;
    char *reply;
} s_ai;

static bool ai_cancelled(void) { return atomic_load(&s_ai.cancel); }

static void ai_worker(void *arg) {
    (void)arg;
    network_lease_t lease = {0};
    esp_err_t err = network_service_acquire(NETWORK_USE_AI, &lease);
    if (err == ESP_OK && !network_service_wait_ready_cancelable(&lease, 18000, ai_cancelled))
        err = ESP_ERR_TIMEOUT;
    if (err == ESP_OK && !ai_cancelled()) {
        atomic_store(&s_ai.state, AI_STATE_THINKING);
        const char *sys_prompt =
            "你是墨水屏阅读器的中文阅读助手。回答简洁清晰、分点易读，控制在 300 字以内，不使用复杂 Markdown 表格。";
        char *user_buf = malloc(1600);
        if (!user_buf) {
            err = ESP_ERR_NO_MEM;
        } else {
            snprintf(user_buf, 1600, "书名：%s\n章节：%s\n%s：%s\n\n问题：%s",
                     s_ai.request.book_title[0] ? s_ai.request.book_title : "当前书籍",
                     s_ai.request.chapter_title[0] ? s_ai.request.chapter_title : "正文",
                     s_ai.request.is_selection ? "选中原文" : "当前页内容",
                     s_ai.request.context,
                     s_ai.request.question);
            err = ai_http_chat(&s_ai.config, sys_prompt, user_buf, s_ai.reply, AI_REPLY_MAX_BYTES, ai_cancelled);
            free(user_buf);
        }
    }
    network_service_release(&lease);
    ai_config_clear(&s_ai.config, sizeof(s_ai.config));
    if (!ai_cancelled()) {
        atomic_store(&s_ai.error, err);
        atomic_store(&s_ai.state, err == ESP_OK ? AI_STATE_READY : AI_STATE_ERROR);
    } else {
        atomic_store(&s_ai.state, AI_STATE_IDLE);
    }
    atomic_store(&s_ai.running, false);
    vTaskDelete(NULL);
}

esp_err_t ai_service_start(const ai_request_t *req) {
    if (!req || !req->question[0]) return ESP_ERR_INVALID_ARG;
    if (atomic_load(&s_ai.running)) return ESP_ERR_INVALID_STATE;
    ai_config_t cfg = {0};
    esp_err_t err = ai_config_load(&cfg);
    if (err != ESP_OK) {
        atomic_store(&s_ai.error, err);
        atomic_store(&s_ai.state, AI_STATE_ERROR);
        return err;
    }
    if (!s_ai.reply) {
        s_ai.reply = heap_caps_calloc(1, AI_REPLY_MAX_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_ai.reply) s_ai.reply = calloc(1, AI_REPLY_MAX_BYTES);
        if (!s_ai.reply) {
            ai_config_clear(&cfg, sizeof(cfg));
            atomic_store(&s_ai.error, ESP_ERR_NO_MEM);
            atomic_store(&s_ai.state, AI_STATE_ERROR);
            return ESP_ERR_NO_MEM;
        }
    }
    s_ai.reply[0] = 0;
    s_ai.config = cfg;
    ai_config_clear(&cfg, sizeof(cfg));
    s_ai.request = *req;
    atomic_store(&s_ai.cancel, false);
    atomic_store(&s_ai.error, ESP_OK);
    atomic_store(&s_ai.state, AI_STATE_CONNECTING);
    atomic_store(&s_ai.running, true);
    ++s_ai.sequence;
    if (xTaskCreate(ai_worker, "reader_ai", 6144, NULL, 4, NULL) != pdPASS) {
        ai_config_clear(&s_ai.config, sizeof(s_ai.config));
        atomic_store(&s_ai.running, false);
        atomic_store(&s_ai.error, ESP_ERR_NO_MEM);
        atomic_store(&s_ai.state, AI_STATE_ERROR);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void ai_service_poll(void) {
    if (!atomic_load(&s_ai.running) && atomic_load(&s_ai.state) == AI_STATE_IDLE && s_ai.reply) {
        free(s_ai.reply);
        s_ai.reply = NULL;
    }
}

ai_status_t ai_service_status(void) {
    return (ai_status_t){
        .state = (ai_state_t)atomic_load(&s_ai.state),
        .error = atomic_load(&s_ai.error),
        .sequence = s_ai.sequence,
    };
}

const char *ai_service_reply(void) {
    return (atomic_load(&s_ai.state) == AI_STATE_READY && s_ai.reply) ? s_ai.reply : "";
}

void ai_service_cancel(void) {
    atomic_store(&s_ai.cancel, true);
    if (!atomic_load(&s_ai.running)) {
        atomic_store(&s_ai.state, AI_STATE_IDLE);
        atomic_store(&s_ai.error, ESP_OK);
        if (s_ai.reply) {
            free(s_ai.reply);
            s_ai.reply = NULL;
        }
    }
}
