/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：AI 阅读助手 HTTPS 配置管理与 OpenAI 兼容请求实现，严格校验证书、不追随重定向并清零密钥。
 * English: AI assistant HTTPS config and OpenAI-compatible client with TLS verification, no redirects, and secret wiping.
 */
#include "ai_http_client.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "http_parser.h"
#include "nvs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ai_config_clear(void *data, size_t length) {
    volatile uint8_t *bytes = data;
    while (length--) *bytes++ = 0;
}

static bool valid_url(const char *value) {
    struct http_parser_url url;
    http_parser_url_init(&url);
    if (strncmp(value, "https://", 8) || http_parser_parse_url(value, strlen(value), 0, &url)) return false;
    if (!(url.field_set & (1u << UF_HOST))) return false;
    return !(url.field_set & ((1u << UF_USERINFO) | (1u << UF_QUERY) | (1u << UF_FRAGMENT)));
}

static bool plain_ascii(const char *value) {
    for (; *value; ++value) if ((unsigned char)*value <= 32 || (unsigned char)*value >= 127) return false;
    return true;
}

static bool config_valid(const ai_config_t *config) {
    return valid_url(config->base_url) && plain_ascii(config->base_url) &&
           plain_ascii(config->api_key) && config->model[0] && plain_ascii(config->model);
}

esp_err_t ai_config_load(ai_config_t *out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    *out = (ai_config_t){0};
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("reader_ai", NVS_READONLY, &nvs);
    if (err != ESP_OK) return err;
    size_t bytes = sizeof(*out);
    err = nvs_get_blob(nvs, "endpoint_v1", out, &bytes);
    nvs_close(nvs);
    if (err == ESP_OK && (bytes != sizeof(*out) || !memchr(out->base_url, 0, sizeof(out->base_url)) ||
        !memchr(out->api_key, 0, sizeof(out->api_key)) || !memchr(out->model, 0, sizeof(out->model)) ||
        !config_valid(out))) err = ESP_ERR_INVALID_ARG;
    if (err != ESP_OK) ai_config_clear(out, sizeof(*out));
    return err;
}

static bool json_field(cJSON *json, const char *key, char *value, size_t capacity) {
    cJSON *field = cJSON_GetObjectItemCaseSensitive(json, key);
    if (!cJSON_IsString(field) || strlen(field->valuestring) >= capacity) return false;
    strcpy(value, field->valuestring);
    return true;
}

esp_err_t ai_config_save_json(const char *body, size_t length) {
    if (!body || length > 1536) return ESP_ERR_INVALID_SIZE;
    const char *end = NULL;
    cJSON *json = cJSON_ParseWithLengthOpts(body, length, &end, false);
    while (end && end < body + length && (*end == ' ' || *end == '\r' || *end == '\n' || *end == '\t')) ++end;
    ai_config_t config = {0};
    esp_err_t err = ESP_ERR_INVALID_ARG;
    cJSON *key = cJSON_GetObjectItemCaseSensitive(json, "api_key");
    if (end == body + length && cJSON_IsObject(json) &&
        json_field(json, "base_url", config.base_url, sizeof(config.base_url)) &&
        json_field(json, "api_key", config.api_key, sizeof(config.api_key)) &&
        json_field(json, "model", config.model, sizeof(config.model)) &&
        config_valid(&config)) {
        nvs_handle_t nvs;
        err = nvs_open("reader_ai", NVS_READWRITE, &nvs);
        if (err == ESP_OK) {
            err = nvs_set_blob(nvs, "endpoint_v1", &config, sizeof(config));
            if (err == ESP_OK) err = nvs_commit(nvs);
            nvs_close(nvs);
        }
    }
    if (cJSON_IsString(key)) ai_config_clear(key->valuestring, strlen(key->valuestring));
    cJSON_Delete(json);
    ai_config_clear(&config, sizeof(config));
    return err;
}

static void copy_utf8_safe(char *dst, size_t cap, const char *src) {
    if (!cap) return;
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n && ((unsigned char)src[n] & 0xc0u) == 0x80u) --n;
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}

esp_err_t ai_http_parse_reply(const char *json_body, size_t length, char *out_reply, size_t out_cap) {
    if (!json_body || !length || !out_reply || !out_cap) return ESP_ERR_INVALID_ARG;
    out_reply[0] = 0;
    cJSON *root = cJSON_ParseWithLength(json_body, length);
    if (!root) return ESP_ERR_INVALID_RESPONSE;
    esp_err_t err = ESP_ERR_INVALID_RESPONSE;
    cJSON *choices = cJSON_GetObjectItemCaseSensitive(root, "choices");
    if (cJSON_IsArray(choices) && cJSON_GetArraySize(choices) > 0) {
        cJSON *first = cJSON_GetArrayItem(choices, 0);
        cJSON *msg = cJSON_GetObjectItemCaseSensitive(first, "message");
        cJSON *content = cJSON_GetObjectItemCaseSensitive(msg, "content");
        if (cJSON_IsString(content) && content->valuestring[0]) {
            copy_utf8_safe(out_reply, out_cap, content->valuestring);
            err = ESP_OK;
        }
    }
    cJSON_Delete(root);
    return err;
}

esp_err_t ai_http_chat(const ai_config_t *config, const char *system_prompt, const char *user_prompt,
                       char *out_reply, size_t out_cap, bool (*cancelled)(void)) {
    if (!config || !config_valid(config) || !user_prompt || !out_reply || out_cap < 64) return ESP_ERR_INVALID_ARG;
    out_reply[0] = 0;
    char url[272];
    size_t blen = strlen(config->base_url);
    while (blen > 0 && config->base_url[blen - 1] == '/') --blen;
    const char *suffix = (blen >= 3 && !memcmp(config->base_url + blen - 3, "/v1", 3))
        ? "/chat/completions" : "/v1/chat/completions";
    snprintf(url, sizeof(url), "%.*s%s", (int)blen, config->base_url, suffix);

    cJSON *root = cJSON_CreateObject();
    cJSON *msgs = cJSON_CreateArray();
    if (!root || !msgs) { cJSON_Delete(root); cJSON_Delete(msgs); return ESP_ERR_NO_MEM; }
    cJSON_AddStringToObject(root, "model", config->model);
    cJSON_AddNumberToObject(root, "max_tokens", 512);
    cJSON_AddNumberToObject(root, "temperature", 0.4);
    if (system_prompt && system_prompt[0]) {
        cJSON *sys = cJSON_CreateObject();
        cJSON_AddStringToObject(sys, "role", "system");
        cJSON_AddStringToObject(sys, "content", system_prompt);
        cJSON_AddItemToArray(msgs, sys);
    }
    cJSON *usr = cJSON_CreateObject();
    cJSON_AddStringToObject(usr, "role", "user");
    cJSON_AddStringToObject(usr, "content", user_prompt);
    cJSON_AddItemToArray(msgs, usr);
    cJSON_AddItemToObject(root, "messages", msgs);
    char *payload = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!payload) return ESP_ERR_NO_MEM;

    esp_http_client_config_t http_cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 25000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_redirect = true,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t client = esp_http_client_init(&http_cfg);
    if (!client) { free(payload); return ESP_ERR_NO_MEM; }
    esp_http_client_set_header(client, "Content-Type", "application/json");
    if (config->api_key[0]) {
        char auth[272];
        snprintf(auth, sizeof(auth), "Bearer %s", config->api_key);
        esp_http_client_set_header(client, "Authorization", auth);
        ai_config_clear(auth, sizeof(auth));
    }
    size_t plen = strlen(payload);
    esp_err_t err = esp_http_client_open(client, (int)plen);
    if (err == ESP_OK) {
        int written = esp_http_client_write(client, payload, (int)plen);
        if (written != (int)plen) err = ESP_FAIL;
    }
    free(payload);
    if (err == ESP_OK && cancelled && cancelled()) err = ESP_ERR_INVALID_STATE;
    if (err == ESP_OK) {
        int headers = esp_http_client_fetch_headers(client);
        int status = esp_http_client_get_status_code(client);
        if (headers < 0 || status < 200 || status >= 300) err = ESP_ERR_INVALID_RESPONSE;
    }
    char *raw = NULL;
    size_t raw_len = 0;
    const size_t raw_cap = 16384;
    if (err == ESP_OK) {
        raw = malloc(raw_cap);
        if (!raw) err = ESP_ERR_NO_MEM;
    }
    while (err == ESP_OK && raw_len + 1 < raw_cap) {
        if (cancelled && cancelled()) { err = ESP_ERR_INVALID_STATE; break; }
        int got = esp_http_client_read(client, raw + raw_len, (int)(raw_cap - 1 - raw_len));
        if (got < 0) { err = ESP_FAIL; break; }
        if (got == 0) break;
        raw_len += (size_t)got;
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (err == ESP_OK) {
        raw[raw_len] = 0;
        err = ai_http_parse_reply(raw, raw_len, out_reply, out_cap);
    }
    free(raw);
    return err;
}
