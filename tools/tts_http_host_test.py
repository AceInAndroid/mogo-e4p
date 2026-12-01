#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""用 SDK 替身验证真实 TTS HTTPS 会话的 DNS 取消和响应准入。
Exercise production TTS HTTPS DNS cancellation and response admission with SDK doubles.
"""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / 'main/services/tts_http_client.c').read_text()
production = source[source.index('static esp_err_t http_event('):]
fixture = r'''
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "tts_http_client.h"
#define ESP_ERR_HTTP_EAGAIN 102
#define ERR_OK 0
#define ERR_INPROGRESS 1
#define IPADDR_STRLEN_MAX 46
#define IP_IS_V6(ip) false
typedef int err_t;
typedef int ip_addr_t;
typedef void (*dns_callback_t)(const char *, const ip_addr_t *, void *);
enum {UF_HOST, UF_PORT};
struct http_parser_url {unsigned field_set, port; struct {unsigned off, len;} field_data[2];};
static void http_parser_url_init(struct http_parser_url *url) { *url = (struct http_parser_url){0}; }
static bool valid_url(const char *url) { return !strncmp(url, "https://", 8); }
static int http_parser_parse_url(const char *url, size_t len, int method, struct http_parser_url *out) {
    (void)len; (void)method;
    assert(valid_url(url));
    out->field_set = (1u << UF_HOST) | (1u << UF_PORT);
    out->field_data[UF_HOST].off = 8;
    out->field_data[UF_HOST].len = strlen("proxy.example");
    out->port = 8443;
    return 0;
}
static unsigned dns_calls, delays, created, closed, performed, received;
static bool cancel, stall, refuse_post, invalid_type, rejected_body, stall_http, paced_body, idle_http;
static unsigned paced_chunks;
static int64_t network_us;
static int status_code = 200;
static dns_callback_t late_callback;
static void (*queued_dns)(void *);
static bool cancelled(void) { return cancel; }
static bool ipaddr_aton(const char *host, ip_addr_t *ip) { (void)host; (void)ip; return false; }
static char *ipaddr_ntoa_r(const ip_addr_t *ip, char *out, int cap) {
    assert(*ip == 42);
    snprintf(out, cap, "192.0.2.42"); return out;
}
static err_t tcpip_try_callback(void (*callback)(void *), void *context) {
    assert(!context);
    if (refuse_post) return -1;
    queued_dns = callback;
    return ERR_OK;
}
static err_t dns_gethostbyname(const char *host, ip_addr_t *ip, dns_callback_t done, void *context) {
    assert(!strcmp(host, "proxy.example") && !context);
    ++dns_calls;
    if (stall) { late_callback = done; return ERR_INPROGRESS; }
    *ip = 42;
    return ERR_OK;
}
static int64_t esp_timer_get_time(void) { return network_us + delays * INT64_C(1000); }
static void vTaskDelay(unsigned ticks) {
    assert(ticks == 1);
    ++delays;
    if (queued_dns) { void (*begin)(void *) = queued_dns; queued_dns = NULL; begin(NULL); }
    if (stall || stall_http) cancel = true;
}

enum {HTTP_METHOD_POST, HTTP_EVENT_ON_HEADER, HTTP_EVENT_ON_DATA};
typedef struct esp_http_client { const char *data; char auth[32]; } *esp_http_client_handle_t;
typedef struct {
    int event_id, data_len;
    const char *header_key, *header_value, *data;
    void *user_data;
    esp_http_client_handle_t client;
} esp_http_client_event_t;
typedef struct {
    const char *url, *common_name;
    int method, max_authorization_retries, buffer_size, timeout_ms;
    bool disable_auto_redirect, keep_alive_enable, is_async;
    void (*crt_bundle_attach)(void);
    esp_err_t (*event_handler)(esp_http_client_event_t *);
    void *user_data;
} esp_http_client_config_t;
static struct esp_http_client handle;
static esp_http_client_config_t options;
static void esp_crt_bundle_attach(void) {}
static esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config) {
    assert(!strcmp(config->url, "https://192.0.2.42:8443/custom/v1/audio/speech"));
    assert(!strcmp(config->common_name, "proxy.example") && config->crt_bundle_attach == esp_crt_bundle_attach);
    assert(config->disable_auto_redirect && config->is_async && config->keep_alive_enable);
    options = *config;
    ++created;
    return &handle;
}
static esp_err_t esp_http_client_set_header(esp_http_client_handle_t h, const char *key, const char *value) {
    if (!strcmp(key, "Host")) assert(!strcmp(value, "proxy.example:8443"));
    else if (!strcmp(key, "Authorization")) snprintf(h->auth, sizeof(h->auth), "%s", value);
    else assert(!strcmp(key, "Content-Type") && !strcmp(value, "application/json"));
    return ESP_OK;
}
static esp_err_t esp_http_client_get_header(esp_http_client_handle_t h, const char *key, char **value) {
    assert(!strcmp(key, "Authorization")); *value = h->auth; return ESP_OK;
}
static esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t h, const char *body, int size) {
    assert(body ? size == (int)strlen(body) : size == 0); h->data = body; return ESP_OK;
}
static int esp_http_client_get_status_code(esp_http_client_handle_t h) { assert(h == &handle); return status_code; }
static esp_err_t esp_http_client_perform(esp_http_client_handle_t h) {
    assert(h->data && !strcmp(h->auth, "Bearer fixture"));
    ++performed;
    if (idle_http) { network_us += 5000000; return ESP_ERR_HTTP_EAGAIN; }
    if ((!paced_body && performed % 2) || stall_http) return ESP_ERR_HTTP_EAGAIN;
    if (paced_body) network_us += 12000000;
    esp_http_client_event_t event = {.event_id = HTTP_EVENT_ON_HEADER, .user_data = options.user_data,
        .client = h, .header_key = "Content-Type", .header_value = invalid_type ? "text/html" : "audio/mpeg; test=yes"};
    options.event_handler(&event);
    event.event_id = HTTP_EVENT_ON_DATA;
    event.data = "mp3";
    event.data_len = 3;
    options.event_handler(&event);
    return paced_body && ++paced_chunks < 3 ? ESP_ERR_HTTP_EAGAIN : ESP_OK;
}
static void esp_http_client_cleanup(esp_http_client_handle_t h) { assert(!h->data && !h->auth[0]); ++closed; }
void tts_config_clear(void *data, size_t len) { memset(data, 0, len); }
typedef char cJSON;
static cJSON *cJSON_CreateObject(void) { return malloc(1); }
static bool cJSON_AddStringToObject(cJSON *object, const char *key, const char *value) {
    return object && *key && *value;
}
static bool cJSON_AddNumberToObject(cJSON *object, const char *key, double value) {
    return object && !strcmp(key, "speed") && value == 1.25;
}
static char *cJSON_PrintUnformatted(cJSON *object) { assert(object); return strdup("{}"); }
#define cJSON_Delete free
#define cJSON_free free
static bool receive(void *context, const void *data, size_t len) {
    assert(!context && len == 3 && !memcmp(data, "mp3", len));
    ++received;
    return !rejected_body;
}
'''
cases = r'''
int main(void) {
    tts_http_client_t client = {.receive = receive, .cancelled = cancelled};
    const tts_config_t config = {.base_url = "https://proxy.example:8443/custom/v1/", .api_key = "fixture",
        .model = "tts-1", .voice = "alloy"};
    refuse_post = true;
    assert(tts_http_open(&client, &config) == ESP_ERR_NO_MEM && !created && !dns_calls);
    refuse_post = false;
    stall = true;
    assert(tts_http_open(&client, &config) == ESP_ERR_TIMEOUT && !created && dns_calls == 1 && delays == 1);
    assert(late_callback && !client.handle);
    cancel = stall = false;
    assert(tts_http_open(&client, &config) == ESP_ERR_INVALID_STATE && !created);
    int ip = 42;
    late_callback("proxy.example", &ip, NULL);
    assert(tts_http_open(&client, &config) == ESP_OK && created == 1 && dns_calls == 2);
    assert(tts_http_sentence(&client, &config, "first", 125) == ESP_OK && received == 1);
    assert(tts_http_sentence(&client, &config, "second", 125) == ESP_OK && received == 2 && created == 1);
    status_code = 503;
    assert(tts_http_sentence(&client, &config, "error", 125) != ESP_OK && received == 2);
    status_code = 200;
    invalid_type = true;
    assert(tts_http_sentence(&client, &config, "wrong type", 125) != ESP_OK && received == 2);
    invalid_type = false;
    rejected_body = true;
    assert(tts_http_sentence(&client, &config, "overflow", 125) != ESP_OK && received == 3);
    rejected_body = false;
    paced_body = true;
    assert(tts_http_sentence(&client, &config, "long", 125) == ESP_OK && paced_chunks == 3 && received == 6);
    paced_body = false;
    idle_http = true;
    assert(tts_http_sentence(&client, &config, "idle", 125) == ESP_ERR_TIMEOUT && !handle.data);
    idle_http = false;
    stall_http = true;
    assert(tts_http_sentence(&client, &config, "cancel", 125) == ESP_ERR_TIMEOUT && !handle.data);
    tts_http_close(&client);
    assert(closed == 1 && !client.handle);
    puts("PASS: production HTTPS cancels DNS and transfers, discards late DNS results, preserves TLS name and authority, reuses connections, allows paced audio, times out idle reads and rejects non-MP3/error/overflow responses");
}
'''
with tempfile.TemporaryDirectory(prefix='mogo-tts-http-') as work:
    unit = Path(work) / 'test.c'
    unit.write_text(fixture + production + cases)
    binary = Path(work) / 'test'
    subprocess.run(shlex.split(os.environ.get('CC', 'cc')) + [
        '-std=c11', '-D_POSIX_C_SOURCE=200809L', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined', '-Imain/services', '-Itools/book_storage_stubs',
        str(unit), '-o', str(binary),
    ], cwd=root, check=True)
    subprocess.run([str(binary)], check=True)
