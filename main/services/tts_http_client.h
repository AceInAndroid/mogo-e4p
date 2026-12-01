/* 中文：HTTPS 听书配置与会话。/ English: HTTPS narration configuration and session. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"


typedef struct {
    char base_url[225], api_key[257], model[65], voice[33];
} tts_config_t;

typedef struct {
    struct esp_http_client *handle;
    bool mp3, rejected;
    int64_t last_body_us;
    char hostname[sizeof(((tts_config_t *)0)->base_url)];
    bool (*receive)(void *context, const void *data, size_t len);
    bool (*cancelled)(void);
    void *context;
} tts_http_client_t;

esp_err_t tts_config_load(tts_config_t *out);
esp_err_t tts_config_save_json(const char *body, size_t length);
void tts_config_clear(void *data, size_t length);
esp_err_t tts_http_open(tts_http_client_t *client, const tts_config_t *config);
esp_err_t tts_http_sentence(tts_http_client_t *client, const tts_config_t *config, const char *text, unsigned speed);
void tts_http_close(tts_http_client_t *client);
