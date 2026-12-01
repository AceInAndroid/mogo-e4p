/*
 * SPDX-FileCopyrightText: 2026 mogo-e4p contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：伴侣云同步后台服务：NVS 令牌管理、6 位码配对、HTTPS 轮询、R2 直下与生命周期交还。
 * English: Companion cloud sync worker: NVS token persistence, 6-digit pairing, HTTPS poll, R2 download and lifecycle handoff.
 */
#include "cloud_sync_service.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cJSON.h"

#ifndef CLOUD_SYNC_HOST_TEST
#include "board_sd.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "http_parser.h"
#include "memory_manager.h"
#include "network_service.h"
#include "nvs.h"
#include "storage_jobs.h"
#include "usb_storage.h"
#include <stdatomic.h>
#endif

static bool copy_str(const char *src, char *dst, size_t cap) {
    if (!src || !dst || !cap) return false;
    size_t n = strlen(src);
    if (n >= cap) return false;
    memcpy(dst, src, n + 1u);
    return true;
}

bool cloud_sync_valid_url(const char *url) {
    if (!url || strncmp(url, "https://", 8) != 0) return false;
    size_t len = strlen(url);
    if (len <= 8u || len >= CLOUD_SYNC_URL_MAX) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 32u || c >= 127u) return false;
    }
    if (strchr(url + 8, '?') || strchr(url + 8, '#') || strchr(url + 8, '@')) return false;
    const char *host = url + 8;
    return host[0] != '/' && host[0] != '.';
}

uint32_t cloud_sync_interval_seconds(cloud_sync_interval_t interval) {
    switch (interval) {
        case CLOUD_SYNC_INTERVAL_30M: return 1800u;
        case CLOUD_SYNC_INTERVAL_2H: return 7200u;
        case CLOUD_SYNC_INTERVAL_6H: return 21600u;
        default: return 0u;
    }
}

bool cloud_sync_parse_pair_reply(const char *json, size_t len, cloud_sync_pair_reply_t *out) {
    if (!json || !len || !out) return false;
    memset(out, 0, sizeof(*out));
    cJSON *root = cJSON_ParseWithLength(json, len);
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); return false; }

    const cJSON *j_ok = cJSON_GetObjectItemCaseSensitive(root, "ok");
    const cJSON *j_code = cJSON_GetObjectItemCaseSensitive(root, "code");
    const cJSON *j_sec = cJSON_GetObjectItemCaseSensitive(root, "device_secret");
    const cJSON *j_exp = cJSON_GetObjectItemCaseSensitive(root, "expires_in");
    const cJSON *j_poll = cJSON_GetObjectItemCaseSensitive(root, "poll_interval");

    bool ok = cJSON_IsTrue(j_ok) && cJSON_IsString(j_code) && strlen(j_code->valuestring) == 6u &&
              cJSON_IsString(j_sec) && j_sec->valuestring[0] &&
              copy_str(j_code->valuestring, out->code, sizeof(out->code)) &&
              copy_str(j_sec->valuestring, out->device_secret, sizeof(out->device_secret));
    if (ok) {
        out->expires_in = cJSON_IsNumber(j_exp) && j_exp->valueint > 0 ? (unsigned)j_exp->valueint : 600u;
        out->poll_interval = cJSON_IsNumber(j_poll) && j_poll->valueint > 0 ? (unsigned)j_poll->valueint : 3u;
    }
    cJSON_Delete(root);
    return ok;
}

bool cloud_sync_parse_claim_reply(const char *json, size_t len, cloud_sync_claim_reply_t *out) {
    if (!json || !len || !out) return false;
    memset(out, 0, sizeof(*out));
    cJSON *root = cJSON_ParseWithLength(json, len);
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); return false; }

    const cJSON *j_ok = cJSON_GetObjectItemCaseSensitive(root, "ok");
    const cJSON *j_status = cJSON_GetObjectItemCaseSensitive(root, "status");
    if (!cJSON_IsTrue(j_ok) || !cJSON_IsString(j_status)) {
        cJSON_Delete(root);
        return false;
    }
    if (strcmp(j_status->valuestring, "pending") == 0) {
        cJSON_Delete(root);
        return true;
    }
    if (strcmp(j_status->valuestring, "bound") != 0) {
        cJSON_Delete(root);
        return false;
    }

    const cJSON *j_dev = cJSON_GetObjectItemCaseSensitive(root, "device_id");
    const cJSON *j_acc = cJSON_GetObjectItemCaseSensitive(root, "access_token");
    const cJSON *j_ref = cJSON_GetObjectItemCaseSensitive(root, "refresh_token");
    const cJSON *j_ble = cJSON_GetObjectItemCaseSensitive(root, "ble_secret");
    const cJSON *j_hint = cJSON_GetObjectItemCaseSensitive(root, "account_hint");

    bool ok = cJSON_IsNumber(j_dev) && j_dev->valuedouble > 0 &&
              cJSON_IsString(j_acc) && j_acc->valuestring[0] &&
              cJSON_IsString(j_ref) && j_ref->valuestring[0] &&
              cJSON_IsString(j_ble) && strlen(j_ble->valuestring) == 64u &&
              copy_str(j_acc->valuestring, out->access_token, sizeof(out->access_token)) &&
              copy_str(j_ref->valuestring, out->refresh_token, sizeof(out->refresh_token)) &&
              copy_str(j_ble->valuestring, out->ble_secret, sizeof(out->ble_secret));
    if (ok) {
        out->bound = true;
        out->device_id = (int64_t)j_dev->valuedouble;
        if (cJSON_IsString(j_hint)) {
            (void)copy_str(j_hint->valuestring, out->account_hint, sizeof(out->account_hint));
        }
    }
    cJSON_Delete(root);
    return ok;
}

size_t cloud_sync_parse_poll_items(const char *json, size_t len, cloud_sync_poll_item_t *out, size_t cap) {
    if (!json || !len || !out || !cap) return 0;
    cJSON *root = cJSON_ParseWithLength(json, len);
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); return 0; }
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(root, "items");
    if (!cJSON_IsArray(items)) { cJSON_Delete(root); return 0; }

    size_t count = 0;
    int total = cJSON_GetArraySize(items);
    for (int i = 0; i < total && count < cap; ++i) {
        const cJSON *entry = cJSON_GetArrayItem(items, i);
        const cJSON *j_url = cJSON_GetObjectItemCaseSensitive(entry, "download_url");
        if (!cJSON_IsObject(entry) || !cJSON_IsString(j_url) || strncmp(j_url->valuestring, "https://", 8) != 0) {
            continue;
        }
        char *serialized = cJSON_PrintUnformatted(entry);
        if (!serialized) continue;
        cloud_sync_poll_item_t parsed = {0};
        bool ok = sync_envelope_parse_json(serialized, strlen(serialized), &parsed.envelope) &&
                  copy_str(j_url->valuestring, parsed.download_url, sizeof(parsed.download_url));
        cJSON_free(serialized);
        if (ok) out[count++] = parsed;
    }
    cJSON_Delete(root);
    return count;
}

#ifndef CLOUD_SYNC_HOST_TEST

#define CLOUD_NVS_NS "mogo_cloud"
#define CLOUD_TASK_STACK 8192u
#define CLOUD_JSON_MAX 8192u

typedef enum {
    JOB_PAIR = 0,
    JOB_SYNC_MANUAL,
    JOB_SYNC_AUTO,
} cloud_job_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static cloud_sync_status_t s_status;
static char s_access_token[CLOUD_SYNC_TOKEN_MAX];
static char s_refresh_token[CLOUD_SYNC_TOKEN_MAX];
static char s_ble_secret[65];
static atomic_bool s_busy, s_cancel, s_media_gone;
static int64_t s_last_auto_ms;
static bool s_wake_polled;

static void clear_secret(void *ptr, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    while (n--) *p++ = 0;
}

static void device_uid_hex(char out[32]) {
    uint8_t mac[6] = {0};
    (void)esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out, 32, "mogo-s31-%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static void read_nvs_str(nvs_handle_t h, const char *key, char *out, size_t cap) {
    size_t len = cap;
    if (nvs_get_str(h, key, out, &len) != ESP_OK) out[0] = '\0';
}

void cloud_sync_init(void) {
    portENTER_CRITICAL(&s_lock);
    memset(&s_status, 0, sizeof(s_status));
    snprintf(s_status.server_url, sizeof(s_status.server_url), "%s", CLOUD_SYNC_DEFAULT_URL);
    clear_secret(s_access_token, sizeof(s_access_token));
    clear_secret(s_refresh_token, sizeof(s_refresh_token));
    clear_secret(s_ble_secret, sizeof(s_ble_secret));
    portEXIT_CRITICAL(&s_lock);

    nvs_handle_t h;
    if (nvs_open(CLOUD_NVS_NS, NVS_READONLY, &h) != ESP_OK) return;

    char url[CLOUD_SYNC_URL_MAX] = {0};
    char acc[CLOUD_SYNC_TOKEN_MAX] = {0};
    char ref[CLOUD_SYNC_TOKEN_MAX] = {0};
    char ble[65] = {0};
    char hint[CLOUD_SYNC_HINT_MAX] = {0};
    uint8_t interval = 0, ble_wake = 0;
    uint32_t last_sync = 0;

    read_nvs_str(h, "server_url", url, sizeof(url));
    read_nvs_str(h, "access_tok", acc, sizeof(acc));
    read_nvs_str(h, "refresh_tok", ref, sizeof(ref));
    read_nvs_str(h, "ble_secret", ble, sizeof(ble));
    read_nvs_str(h, "hint", hint, sizeof(hint));
    (void)nvs_get_u8(h, "interval", &interval);
    (void)nvs_get_u8(h, "ble_wake", &ble_wake);
    (void)nvs_get_u32(h, "last_sync", &last_sync);
    nvs_close(h);

    portENTER_CRITICAL(&s_lock);
    if (cloud_sync_valid_url(url)) copy_str(url, s_status.server_url, sizeof(s_status.server_url));
    if (acc[0] && ref[0]) {
        copy_str(acc, s_access_token, sizeof(s_access_token));
        copy_str(ref, s_refresh_token, sizeof(s_refresh_token));
        copy_str(ble, s_ble_secret, sizeof(s_ble_secret));
        copy_str(hint, s_status.account_hint, sizeof(s_status.account_hint));
        s_status.bound = true;
    }
    if (interval < CLOUD_SYNC_INTERVAL_COUNT) s_status.interval = (cloud_sync_interval_t)interval;
    s_status.ble_wake_enabled = ble_wake != 0;
    s_status.last_sync_utc = last_sync;
    portEXIT_CRITICAL(&s_lock);

    clear_secret(acc, sizeof(acc));
    clear_secret(ref, sizeof(ref));
    clear_secret(ble, sizeof(ble));
}

cloud_sync_status_t cloud_sync_status(void) {
    portENTER_CRITICAL(&s_lock);
    cloud_sync_status_t copy = s_status;
    copy.busy = atomic_load(&s_busy);
    portEXIT_CRITICAL(&s_lock);
    return copy;
}

static esp_err_t persist_binding_nvs(const char *acc, const char *ref, const char *ble, const char *hint) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(CLOUD_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_str(h, "access_tok", acc);
    if (err == ESP_OK) err = nvs_set_str(h, "refresh_tok", ref);
    if (err == ESP_OK && ble) err = nvs_set_str(h, "ble_secret", ble);
    if (err == ESP_OK && hint) err = nvs_set_str(h, "hint", hint);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static void clear_binding_state(const char *msg) {
    nvs_handle_t h;
    if (nvs_open(CLOUD_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        (void)nvs_erase_key(h, "access_tok");
        (void)nvs_erase_key(h, "refresh_tok");
        (void)nvs_erase_key(h, "ble_secret");
        (void)nvs_erase_key(h, "hint");
        (void)nvs_commit(h);
        nvs_close(h);
    }
    portENTER_CRITICAL(&s_lock);
    s_status.bound = false;
    s_status.account_hint[0] = '\0';
    s_status.pair_code[0] = '\0';
    s_status.pair_remaining_s = 0;
    if (msg) snprintf(s_status.message, sizeof(s_status.message), "%s", msg);
    clear_secret(s_access_token, sizeof(s_access_token));
    clear_secret(s_refresh_token, sizeof(s_refresh_token));
    clear_secret(s_ble_secret, sizeof(s_ble_secret));
    portEXIT_CRITICAL(&s_lock);
}

static void set_state_msg(cloud_sync_state_t state, const char *msg) {
    portENTER_CRITICAL(&s_lock);
    s_status.state = state;
    if (msg) snprintf(s_status.message, sizeof(s_status.message), "%s", msg);
    portEXIT_CRITICAL(&s_lock);
}

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    FILE *fp;
    bool overflow;
} http_sink_t;

static esp_err_t http_event_cb(esp_http_client_event_t *ev) {
    http_sink_t *sink = ev->user_data;
    if (atomic_load(&s_cancel)) return ESP_FAIL;
    if (ev->event_id == HTTP_EVENT_ON_DATA && ev->data_len > 0 && sink) {
        if (sink->fp) {
            if (atomic_load(&s_media_gone) || fwrite(ev->data, 1, (size_t)ev->data_len, sink->fp) != (size_t)ev->data_len) {
                sink->overflow = true;
                return ESP_FAIL;
            }
        } else if (sink->buf) {
            if (sink->len + (size_t)ev->data_len >= sink->cap) {
                sink->overflow = true;
                return ESP_FAIL;
            }
            memcpy(sink->buf + sink->len, ev->data, (size_t)ev->data_len);
            sink->len += (size_t)ev->data_len;
            sink->buf[sink->len] = '\0';
        }
    }
    return ESP_OK;
}

static esp_err_t http_json_call(const char *url, esp_http_client_method_t method, const char *bearer,
                                const char *req_body, char *resp_buf, size_t resp_cap, int *out_status) {
    http_sink_t sink = {.buf = resp_buf, .cap = resp_cap};
    if (resp_buf && resp_cap) resp_buf[0] = '\0';
    esp_http_client_config_t cfg = {
        .url = url,
        .method = method,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_redirect = true,
        .timeout_ms = 10000,
        .buffer_size = 2048,
        .event_handler = http_event_cb,
        .user_data = &sink,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return ESP_ERR_NO_MEM;
    if (req_body) {
        (void)esp_http_client_set_header(client, "Content-Type", "application/json");
        (void)esp_http_client_set_post_field(client, req_body, (int)strlen(req_body));
    }
    if (bearer && bearer[0]) {
        char auth[CLOUD_SYNC_TOKEN_MAX + 12];
        snprintf(auth, sizeof(auth), "Bearer %s", bearer);
        (void)esp_http_client_set_header(client, "Authorization", auth);
        clear_secret(auth, sizeof(auth));
    }
    esp_err_t err = esp_http_client_perform(client);
    if (out_status) *out_status = err == ESP_OK ? esp_http_client_get_status_code(client) : 0;
    esp_http_client_cleanup(client);
    if (sink.overflow) return ESP_ERR_INVALID_SIZE;
    return err;
}

static esp_err_t http_download_file(const char *url, const char *dst_path, int *out_status) {
    FILE *fp = fopen(dst_path, "wb");
    if (!fp) return ESP_FAIL;
    http_sink_t sink = {.fp = fp};
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_redirect = true,
        .timeout_ms = 15000,
        .buffer_size = 4096,
        .event_handler = http_event_cb,
        .user_data = &sink,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) { fclose(fp); (void)unlink(dst_path); return ESP_ERR_NO_MEM; }
    esp_err_t err = esp_http_client_perform(client);
    int code = err == ESP_OK ? esp_http_client_get_status_code(client) : 0;
    if (out_status) *out_status = code;
    esp_http_client_cleanup(client);
    fflush(fp);
    int fd = fileno(fp);
    if (fd >= 0) (void)fsync(fd);
    fclose(fp);
    if (err != ESP_OK || sink.overflow || code != 200) {
        (void)unlink(dst_path);
        return err != ESP_OK ? err : ESP_FAIL;
    }
    return ESP_OK;
}

static bool refresh_device_tokens(const char *base_url, char *resp_buf, size_t resp_cap) {
    char ref[CLOUD_SYNC_TOKEN_MAX];
    portENTER_CRITICAL(&s_lock);
    copy_str(s_refresh_token, ref, sizeof(ref));
    portEXIT_CRITICAL(&s_lock);
    if (!ref[0]) return false;

    char url[CLOUD_SYNC_URL_MAX + 48];
    snprintf(url, sizeof(url), "%s/api/v1/device/token/refresh", base_url);
    char body[CLOUD_SYNC_TOKEN_MAX + 32];
    snprintf(body, sizeof(body), "{\"refresh_token\":\"%s\"}", ref);
    clear_secret(ref, sizeof(ref));

    int http_code = 0;
    esp_err_t err = http_json_call(url, HTTP_METHOD_POST, NULL, body, resp_buf, resp_cap, &http_code);
    clear_secret(body, sizeof(body));
    if (err != ESP_OK) return false;
    if (http_code == 401 || http_code == 403) {
        clear_binding_state("绑定已失效，请重新绑定");
        return false;
    }
    if (http_code != 200) return false;

    cJSON *root = cJSON_Parse(resp_buf);
    const cJSON *j_acc = cJSON_GetObjectItemCaseSensitive(root, "access_token");
    const cJSON *j_ref = cJSON_GetObjectItemCaseSensitive(root, "refresh_token");
    bool ok = cJSON_IsString(j_acc) && j_acc->valuestring[0] && cJSON_IsString(j_ref) && j_ref->valuestring[0];
    if (ok) {
        if (persist_binding_nvs(j_acc->valuestring, j_ref->valuestring, NULL, NULL) == ESP_OK) {
            portENTER_CRITICAL(&s_lock);
            copy_str(j_acc->valuestring, s_access_token, sizeof(s_access_token));
            copy_str(j_ref->valuestring, s_refresh_token, sizeof(s_refresh_token));
            portEXIT_CRITICAL(&s_lock);
        } else {
            ok = false;
        }
    }
    cJSON_Delete(root);
    return ok;
}

static bool worker_cancelled(void) { return atomic_load(&s_cancel); }

static void run_pair_job(const char *base_url, char *resp_buf, size_t resp_cap) {
    char uid[32];
    device_uid_hex(uid);
    char url[CLOUD_SYNC_URL_MAX + 48], body[128];
    snprintf(url, sizeof(url), "%s/api/v1/device/pair/request", base_url);
    snprintf(body, sizeof(body), "{\"device_uid\":\"%s\"}", uid);

    int code = 0;
    esp_err_t err = http_json_call(url, HTTP_METHOD_POST, NULL, body, resp_buf, resp_cap, &code);
    cloud_sync_pair_reply_t pair = {0};
    if (err != ESP_OK || code != 200 || !cloud_sync_parse_pair_reply(resp_buf, strlen(resp_buf), &pair)) {
        set_state_msg(CLOUD_SYNC_ERROR, "申请绑定码失败，请检查网络");
        return;
    }

    int64_t start_us = esp_timer_get_time();
    int64_t deadline_us = start_us + (int64_t)pair.expires_in * 1000000LL;
    portENTER_CRITICAL(&s_lock);
    s_status.state = CLOUD_SYNC_PAIRING;
    copy_str(pair.code, s_status.pair_code, sizeof(s_status.pair_code));
    s_status.pair_remaining_s = (uint16_t)pair.expires_in;
    snprintf(s_status.message, sizeof(s_status.message), "请在 App 输入上方 6 位绑定码");
    portEXIT_CRITICAL(&s_lock);

    snprintf(url, sizeof(url), "%s/api/v1/device/pair/poll", base_url);
    char poll_body[224];
    snprintf(poll_body, sizeof(poll_body),
             "{\"code\":\"%s\",\"device_uid\":\"%s\",\"device_secret\":\"%s\"}",
             pair.code, uid, pair.device_secret);

    while (!atomic_load(&s_cancel)) {
        int64_t now_us = esp_timer_get_time();
        if (now_us >= deadline_us) {
            set_state_msg(CLOUD_SYNC_ERROR, "绑定码已过期，请重新获取");
            break;
        }
        portENTER_CRITICAL(&s_lock);
        s_status.pair_remaining_s = (uint16_t)((deadline_us - now_us) / 1000000LL);
        portEXIT_CRITICAL(&s_lock);

        int poll_code = 0;
        err = http_json_call(url, HTTP_METHOD_POST, NULL, poll_body, resp_buf, resp_cap, &poll_code);
        if (err == ESP_OK && poll_code == 200) {
            cloud_sync_claim_reply_t claim = {0};
            if (cloud_sync_parse_claim_reply(resp_buf, strlen(resp_buf), &claim) && claim.bound) {
                if (persist_binding_nvs(claim.access_token, claim.refresh_token, claim.ble_secret, claim.account_hint) == ESP_OK) {
                    portENTER_CRITICAL(&s_lock);
                    copy_str(claim.access_token, s_access_token, sizeof(s_access_token));
                    copy_str(claim.refresh_token, s_refresh_token, sizeof(s_refresh_token));
                    copy_str(claim.ble_secret, s_ble_secret, sizeof(s_ble_secret));
                    copy_str(claim.account_hint, s_status.account_hint, sizeof(s_status.account_hint));
                    s_status.bound = true;
                    s_status.pair_code[0] = '\0';
                    s_status.pair_remaining_s = 0;
                    s_status.state = CLOUD_SYNC_DONE;
                    snprintf(s_status.message, sizeof(s_status.message), "绑定成功");
                    portEXIT_CRITICAL(&s_lock);
                } else {
                    set_state_msg(CLOUD_SYNC_ERROR, "保存绑定凭证失败");
                }
                clear_secret(&claim, sizeof(claim));
                break;
            }
        }
        unsigned wait_ms = pair.poll_interval * 1000u;
        for (unsigned elapsed = 0; elapsed < wait_ms && !atomic_load(&s_cancel); elapsed += 100u) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
    clear_secret(poll_body, sizeof(poll_body));
    clear_secret(&pair, sizeof(pair));
}

static void run_sync_job(const char *base_url, char *resp_buf, size_t resp_cap) {
    if (usb_storage_active() || atomic_load(&s_media_gone)) {
        set_state_msg(CLOUD_SYNC_ERROR, "TF 卡不可用");
        return;
    }
    board_sd_info_t sd = {0};
    if (board_sd_get_info(&sd) != ESP_OK || !sd.mounted) {
        set_state_msg(CLOUD_SYNC_ERROR, "请先插入 TF 卡");
        return;
    }

    const esp_app_desc_t *desc = esp_app_get_description();
    char url[CLOUD_SYNC_URL_MAX + 64];
    snprintf(url, sizeof(url), "%s/api/v1/sync/poll?fw=%s", base_url, desc ? desc->version : "1.2.4");

    char tok[CLOUD_SYNC_TOKEN_MAX];
    portENTER_CRITICAL(&s_lock);
    copy_str(s_access_token, tok, sizeof(tok));
    portEXIT_CRITICAL(&s_lock);

    set_state_msg(CLOUD_SYNC_POLLING, "正在检查云端同步任务…");
    int http_code = 0;
    esp_err_t err = http_json_call(url, HTTP_METHOD_GET, tok, NULL, resp_buf, resp_cap, &http_code);
    if (err == ESP_OK && http_code == 401) {
        if (refresh_device_tokens(base_url, resp_buf, resp_cap)) {
            portENTER_CRITICAL(&s_lock);
            copy_str(s_access_token, tok, sizeof(tok));
            portEXIT_CRITICAL(&s_lock);
            err = http_json_call(url, HTTP_METHOD_GET, tok, NULL, resp_buf, resp_cap, &http_code);
        } else {
            clear_secret(tok, sizeof(tok));
            return;
        }
    }
    if (err != ESP_OK || http_code != 200) {
        clear_secret(tok, sizeof(tok));
        set_state_msg(CLOUD_SYNC_ERROR, "拉取同步清单失败");
        return;
    }

    cloud_sync_poll_item_t *items = heap_caps_calloc(CLOUD_SYNC_POLL_ITEMS, sizeof(*items), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!items) {
        clear_secret(tok, sizeof(tok));
        set_state_msg(CLOUD_SYNC_ERROR, "内存不足");
        return;
    }
    size_t count = cloud_sync_parse_poll_items(resp_buf, strlen(resp_buf), items, CLOUD_SYNC_POLL_ITEMS);
    if (count == 0) {
        heap_caps_free(items);
        clear_secret(tok, sizeof(tok));
        portENTER_CRITICAL(&s_lock);
        s_status.state = CLOUD_SYNC_DONE;
        s_status.last_applied = 0;
        snprintf(s_status.message, sizeof(s_status.message), "已是最新，暂无待同步任务");
        portEXIT_CRITICAL(&s_lock);
        return;
    }

    (void)mkdir("/sdcard/.readpico", 0755);
    (void)mkdir("/sdcard/.readpico/sync", 0755);
    const char *staged = "/sdcard/.readpico/sync/incoming.part";

    unsigned applied = 0;
    for (size_t i = 0; i < count && !atomic_load(&s_cancel) && !atomic_load(&s_media_gone); ++i) {
        set_state_msg(CLOUD_SYNC_DOWNLOADING, "正在下载并应用同步内容…");
        int dl_code = 0;
        bool ok = http_download_file(items[i].download_url, staged, &dl_code) == ESP_OK;
        sync_apply_result_t res = {0};
        if (ok) {
            ok = sync_apply_staged_file("/sdcard", &items[i].envelope, staged, sync_apply_firmware_ops(), &res) == ESP_OK;
        }
        if (ok) {
            ++applied;
            if (res.ota_ready) {
                portENTER_CRITICAL(&s_lock);
                s_status.ota_ready = true;
                copy_str(items[i].envelope.target_version, s_status.ota_version, sizeof(s_status.ota_version));
                portEXIT_CRITICAL(&s_lock);
            }
        }
        char ack_url[CLOUD_SYNC_URL_MAX + 32], ack_body[96];
        snprintf(ack_url, sizeof(ack_url), "%s/api/v1/sync/ack", base_url);
        snprintf(ack_body, sizeof(ack_body), "{\"task_id\":\"%s\",\"status\":\"%s\"}",
                 items[i].envelope.task_id, ok ? "acked" : "failed");
        int ack_code = 0;
        (void)http_json_call(ack_url, HTTP_METHOD_POST, tok, ack_body, resp_buf, resp_cap, &ack_code);
    }

    heap_caps_free(items);
    clear_secret(tok, sizeof(tok));

    time_t now_utc = time(NULL);
    if (now_utc > 1700000000) {
        nvs_handle_t h;
        if (nvs_open(CLOUD_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
            (void)nvs_set_u32(h, "last_sync", (uint32_t)now_utc);
            (void)nvs_commit(h);
            nvs_close(h);
        }
    }
    portENTER_CRITICAL(&s_lock);
    s_status.last_applied = applied;
    if (now_utc > 1700000000) s_status.last_sync_utc = (uint32_t)now_utc;
    s_status.state = atomic_load(&s_cancel) ? CLOUD_SYNC_IDLE : CLOUD_SYNC_DONE;
    snprintf(s_status.message, sizeof(s_status.message),
             applied ? "已完成同步 %u 项" : "同步未完成，请重试", applied);
    portEXIT_CRITICAL(&s_lock);
}

static void cloud_worker(void *arg) {
    cloud_job_t job = (cloud_job_t)(uintptr_t)arg;
    char base_url[CLOUD_SYNC_URL_MAX];
    portENTER_CRITICAL(&s_lock);
    copy_str(s_status.server_url, base_url, sizeof(base_url));
    portEXIT_CRITICAL(&s_lock);

    char *resp_buf = heap_caps_malloc(CLOUD_JSON_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!resp_buf) {
        set_state_msg(CLOUD_SYNC_ERROR, "PSRAM 不足");
        atomic_store(&s_busy, false);
        vTaskDelete(NULL);
        return;
    }

    network_lease_t lease = {0};
    network_use_t use = (job == JOB_SYNC_AUTO) ? NETWORK_USE_CLOUD_SYNC_BACKGROUND : NETWORK_USE_CLOUD_SYNC;
    esp_err_t err = network_service_acquire(use, &lease);
    if (err != ESP_OK || !network_service_wait_ready_cancelable(&lease, 15000, worker_cancelled)) {
        if (lease.active) network_service_release(&lease);
        if (!atomic_load(&s_cancel)) set_state_msg(CLOUD_SYNC_ERROR, "网络未就绪");
        heap_caps_free(resp_buf);
        atomic_store(&s_busy, false);
        vTaskDelete(NULL);
        return;
    }

    if (job == JOB_PAIR) run_pair_job(base_url, resp_buf, CLOUD_JSON_MAX);
    else run_sync_job(base_url, resp_buf, CLOUD_JSON_MAX);

    network_service_release(&lease);
    clear_secret(resp_buf, CLOUD_JSON_MAX);
    heap_caps_free(resp_buf);
    atomic_store(&s_busy, false);
    vTaskDelete(NULL);
}

static esp_err_t start_job(cloud_job_t job) {
    if (atomic_load(&s_busy)) return ESP_ERR_INVALID_STATE;
    if (mm_check_capacity(MM_POOL_INTERNAL, 64 * 1024 + 16 * 1024, 6144) != MM_FAIL_NONE) return ESP_ERR_NO_MEM;
    atomic_store(&s_cancel, false);
    atomic_store(&s_media_gone, false);
    atomic_store(&s_busy, true);
    if (xTaskCreate(cloud_worker, "mogo_cloud", CLOUD_TASK_STACK, (void *)(uintptr_t)job, 3, NULL) != pdPASS) {
        atomic_store(&s_busy, false);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t cloud_sync_start_pair(void) { return start_job(JOB_PAIR); }

esp_err_t cloud_sync_start_sync(bool manual) {
    portENTER_CRITICAL(&s_lock);
    bool bound = s_status.bound;
    portEXIT_CRITICAL(&s_lock);
    if (!bound) return ESP_ERR_INVALID_STATE;
    return start_job(manual ? JOB_SYNC_MANUAL : JOB_SYNC_AUTO);
}

void cloud_sync_auto_poll(bool network_idle, int64_t now_ms, uint32_t utc_now) {
    if (!network_idle || atomic_load(&s_busy)) return;
    cloud_sync_status_t st = cloud_sync_status();
    if (!st.bound || st.interval == CLOUD_SYNC_INTERVAL_OFF) return;

    network_status_t net = {0};
    network_service_get_status(&net);
    if (!net.wifi_ready && !net.cellular_ready) return;
    if (now_ms - s_last_auto_ms < 60000) return;

    if (st.interval == CLOUD_SYNC_INTERVAL_ON_WAKE) {
        if (s_wake_polled) return;
        s_wake_polled = true;
        s_last_auto_ms = now_ms;
        (void)cloud_sync_start_sync(false);
        return;
    }

    uint32_t threshold = cloud_sync_interval_seconds(st.interval);
    if (!threshold) return;
    if (utc_now >= 1700000000 && st.last_sync_utc > 0 && utc_now > st.last_sync_utc &&
        (utc_now - st.last_sync_utc) < threshold) {
        return;
    }
    s_last_auto_ms = now_ms;
    (void)cloud_sync_start_sync(false);
}

void cloud_sync_cancel(void) { atomic_store(&s_cancel, true); }

bool cloud_sync_quiesce(unsigned timeout_ms) {
    atomic_store(&s_cancel, true);
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000LL;
    while (atomic_load(&s_busy)) {
        if (esp_timer_get_time() >= deadline) return false;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return true;
}

void cloud_sync_media_lost(void) {
    atomic_store(&s_media_gone, true);
    atomic_store(&s_cancel, true);
}

esp_err_t cloud_sync_unbind(void) {
    if (!cloud_sync_quiesce(1000)) return ESP_ERR_INVALID_STATE;
    clear_binding_state("已解除账号绑定");
    return ESP_OK;
}

esp_err_t cloud_sync_set_server_url(const char *url) {
    if (!cloud_sync_valid_url(url)) return ESP_ERR_INVALID_ARG;
    nvs_handle_t h;
    esp_err_t err = nvs_open(CLOUD_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_str(h, "server_url", url);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK) {
        portENTER_CRITICAL(&s_lock);
        copy_str(url, s_status.server_url, sizeof(s_status.server_url));
        portEXIT_CRITICAL(&s_lock);
    }
    return err;
}

esp_err_t cloud_sync_set_interval(cloud_sync_interval_t interval) {
    if (interval >= CLOUD_SYNC_INTERVAL_COUNT) return ESP_ERR_INVALID_ARG;
    nvs_handle_t h;
    esp_err_t err = nvs_open(CLOUD_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(h, "interval", (uint8_t)interval);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK) {
        portENTER_CRITICAL(&s_lock);
        s_status.interval = interval;
        portEXIT_CRITICAL(&s_lock);
    }
    return err;
}

esp_err_t cloud_sync_set_ble_wake(bool enabled) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(CLOUD_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(h, "ble_wake", enabled ? 1u : 0u);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK) {
        portENTER_CRITICAL(&s_lock);
        s_status.ble_wake_enabled = enabled;
        portEXIT_CRITICAL(&s_lock);
    }
    return err;
}

#endif // CLOUD_SYNC_HOST_TEST
