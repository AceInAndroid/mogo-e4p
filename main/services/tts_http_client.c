/* 中文：复用 HTTPS 连接，校验证书和响应类型，不追随重定向。/ English: Reuse HTTPS connections, verify certificates and response type, and never follow redirects. */
#include "tts_http_client.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "http_parser.h"
#include "nvs.h"
#include "tts_service.h"
#include "lwip/dns.h"
#include "lwip/tcpip.h"
#include <stdatomic.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>

void tts_config_clear(void *data, size_t length) {
    volatile uint8_t *bytes = data;
    while (length--) *bytes++ = 0;
}

tts_audio_default_t tts_audio_default_load(void) {
    nvs_handle_t nvs;
    if (nvs_open("reader_tts", NVS_READONLY, &nvs) != ESP_OK) return (tts_audio_default_t){0};
    uint8_t data[14];
    size_t size = sizeof(data);
    esp_err_t error = nvs_get_blob(nvs, "output_v1", data, &size);
    nvs_close(nvs);
    if (error != ESP_OK || size != sizeof(data) || data[0] > 1 || data[13] ||
        (data[1] && !bt_audio_address_valid((const char *)data + 1)) || (data[0] && !data[1]))
        return (tts_audio_default_t){0};
    tts_audio_default_t value = {.headset = data[0]};
    strcpy(value.address, (const char *)data + 1);
    return value;
}

esp_err_t tts_audio_default_save(const tts_audio_default_t *value) {
    if (!value || value->address[12] || (value->address[0] && !bt_audio_address_valid(value->address)) ||
        (value->headset && !value->address[0])) return ESP_ERR_INVALID_ARG;
    uint8_t data[14] = {value->headset};
    strcpy((char *)data + 1, value->address);
    nvs_handle_t nvs;
    esp_err_t error = nvs_open("reader_tts", NVS_READWRITE, &nvs);
    if (error == ESP_OK) {
        error = nvs_set_blob(nvs, "output_v1", data, sizeof(data));
        if (error == ESP_OK) error = nvs_commit(nvs);
        nvs_close(nvs);
    }
    return error;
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

static bool config_valid(const tts_config_t *config) {
    return valid_url(config->base_url) && plain_ascii(config->base_url) && plain_ascii(config->api_key) &&
           config->model[0] && plain_ascii(config->model) && config->voice[0] && plain_ascii(config->voice);
}

esp_err_t tts_config_load(tts_config_t *out) {
    *out = (tts_config_t){0};
    nvs_handle_t nvs;
    esp_err_t error = nvs_open("reader_tts", NVS_READONLY, &nvs);
    if (error != ESP_OK) return error;
    size_t bytes = sizeof(*out);
    error = nvs_get_blob(nvs, "endpoint_v1", out, &bytes);
    nvs_close(nvs);
    if (error == ESP_OK && (bytes != sizeof(*out) || !memchr(out->base_url, 0, sizeof(out->base_url)) ||
        !memchr(out->api_key, 0, sizeof(out->api_key)) || !memchr(out->model, 0, sizeof(out->model)) ||
        !memchr(out->voice, 0, sizeof(out->voice)) || !config_valid(out))) error = ESP_ERR_INVALID_ARG;
    if (error != ESP_OK) tts_config_clear(out, sizeof(*out));
    return error;
}

static bool json_field(cJSON *json, const char *key, char *value, size_t capacity) {
    cJSON *field = cJSON_GetObjectItemCaseSensitive(json, key);
    if (!cJSON_IsString(field) || strlen(field->valuestring) >= capacity) return false;
    strcpy(value, field->valuestring);
    return true;
}

esp_err_t tts_config_save_json(const char *body, size_t length) {
    if (!body || length > 1536) return ESP_ERR_INVALID_SIZE;
    const char *end = NULL;
    cJSON *json = cJSON_ParseWithLengthOpts(body, length, &end, false);
    while (end && end < body + length && (*end == ' ' || *end == '\r' || *end == '\n' || *end == '\t')) ++end;
    tts_config_t config = {0};
    esp_err_t error = ESP_ERR_INVALID_ARG;
    cJSON *key = cJSON_GetObjectItemCaseSensitive(json, "api_key");
    if (end == body + length && cJSON_IsObject(json) &&
        json_field(json, "base_url", config.base_url, sizeof(config.base_url)) &&
        json_field(json, "api_key", config.api_key, sizeof(config.api_key)) &&
        json_field(json, "model", config.model, sizeof(config.model)) &&
        json_field(json, "voice", config.voice, sizeof(config.voice)) && config_valid(&config)) {
        nvs_handle_t nvs;
        error = nvs_open("reader_tts", NVS_READWRITE, &nvs);
        if (error == ESP_OK) {
            error = nvs_set_blob(nvs, "endpoint_v1", &config, sizeof(config));
            if (error == ESP_OK) error = nvs_commit(nvs);
            nvs_close(nvs);
        }
    }
    if (cJSON_IsString(key)) tts_config_clear(key->valuestring, strlen(key->valuestring));
    cJSON_Delete(json);
    tts_config_clear(&config, sizeof(config));
    return error;
}

static esp_err_t http_event(esp_http_client_event_t *event) {
    tts_http_client_t *client = event->user_data;
    if (client->cancelled()) return ESP_FAIL;
    if (event->event_id == HTTP_EVENT_ON_HEADER && event->header_key && event->header_value &&
        !strcasecmp(event->header_key, "Content-Type")) {
        const char *value = event->header_value;
        client->mp3 = !strncasecmp(value, "audio/mpeg", 10) && (!value[10] || value[10] == ';');
    } else if (event->event_id == HTTP_EVENT_ON_DATA && event->data_len > 0) {
        if (!client->mp3 || esp_http_client_get_status_code(event->client) != 200 ||
            !client->receive(client->context, event->data, event->data_len)) client->rejected = true;
        else client->last_body_us = esp_timer_get_time();
    }
    return client->rejected ? ESP_FAIL : ESP_OK;
}

// DNS 请求拥有独立静态存储，取消后迟到的回调不再持有听书会话或网络租约。
// The resolver owns static storage. A late callback after cancellation retains neither the TTS session nor its network lease.
static struct {
    _Atomic unsigned state;
    char hostname[sizeof(((tts_http_client_t *)0)->hostname)];
    ip_addr_t address;
    bool resolved;
} s_lookup;
enum { DNS_IDLE, DNS_PENDING, DNS_READY, DNS_ABANDONED };

static void dns_finished(const char *name, const ip_addr_t *address, void *context) {
    (void)name;
    (void)context;
    s_lookup.resolved = address != NULL;
    if (address) s_lookup.address = *address;
    unsigned state = DNS_PENDING;
    if (!atomic_compare_exchange_strong(&s_lookup.state, &state, DNS_READY))
        atomic_store(&s_lookup.state, DNS_IDLE);
}

static void dns_begin(void *context) {
    (void)context;
    if (atomic_load(&s_lookup.state) == DNS_ABANDONED) {
        atomic_store(&s_lookup.state, DNS_IDLE);
        return;
    }
    ip_addr_t address;
    err_t result = dns_gethostbyname(s_lookup.hostname, &address, dns_finished, NULL);
    if (result != ERR_INPROGRESS) dns_finished(s_lookup.hostname, result == ERR_OK ? &address : NULL, NULL);
}

static esp_err_t resolve_host(tts_http_client_t *client, ip_addr_t *address) {
    if (client->cancelled()) return ESP_ERR_TIMEOUT;
    if (ipaddr_aton(client->hostname, address)) return ESP_OK;
    unsigned state = DNS_IDLE;
    if (!atomic_compare_exchange_strong(&s_lookup.state, &state, DNS_PENDING)) return ESP_ERR_INVALID_STATE;
    strcpy(s_lookup.hostname, client->hostname);
    if (tcpip_try_callback(dns_begin, NULL) != ERR_OK) {
        atomic_store(&s_lookup.state, DNS_IDLE);
        return ESP_ERR_NO_MEM;
    }
    int64_t deadline = esp_timer_get_time() + INT64_C(4000000);
    while (atomic_load(&s_lookup.state) != DNS_READY) {
        if (client->cancelled() || esp_timer_get_time() >= deadline) {
            state = DNS_PENDING;
            if (!atomic_compare_exchange_strong(&s_lookup.state, &state, DNS_ABANDONED))
                atomic_store(&s_lookup.state, DNS_IDLE);
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(1);
    }
    bool resolved = s_lookup.resolved;
    if (resolved) *address = s_lookup.address;
    atomic_store(&s_lookup.state, DNS_IDLE);
    if (client->cancelled()) return ESP_ERR_TIMEOUT;
    return resolved ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t tts_http_open(tts_http_client_t *client, const tts_config_t *config) {
    struct http_parser_url parsed;
    http_parser_url_init(&parsed);
    const char *url = config->base_url;
    size_t n = strlen(url);
    if (!valid_url(url) || http_parser_parse_url(url, n, 0, &parsed)) return ESP_ERR_INVALID_ARG;
    size_t host_size = parsed.field_data[UF_HOST].len;
    if (host_size >= sizeof(client->hostname)) return ESP_ERR_INVALID_ARG;
    memcpy(client->hostname, url + parsed.field_data[UF_HOST].off, host_size);
    client->hostname[host_size] = 0;
    ip_addr_t ip;
    esp_err_t error = resolve_host(client, &ip);
    if (error != ESP_OK) return error;

    // 数字地址避免 TLS 内部再次阻塞解析，原域名仍用于 SNI、证书校验与 HTTP Host。
    // Connect to the numeric address while retaining the original SNI, certificate name and Host header.
    char address[IPADDR_STRLEN_MAX];
    if (!ipaddr_ntoa_r(&ip, address, sizeof(address))) return ESP_ERR_INVALID_ARG;
    const char *authority_end = strchr(url + 8, '/');
    if (!authority_end) authority_end = url + n;
    unsigned port = parsed.field_set & (1u << UF_PORT) ? parsed.port : 443u;
    if (!port) return ESP_ERR_INVALID_ARG;
    while (n > (size_t)(authority_end - url) && url[n - 1] == '/') --n;
    size_t path_size = n - (size_t)(authority_end - url);
    const char *suffix = path_size >= 3 && !memcmp(url + n - 3, "/v1", 3) ? "/audio/speech" : "/v1/audio/speech";
    char endpoint[sizeof(config->base_url) + IPADDR_STRLEN_MAX + 24];
    bool ipv6 = IP_IS_V6(&ip);
    snprintf(endpoint, sizeof(endpoint), "https://%s%s%s:%u%.*s%s", ipv6 ? "[" : "", address, ipv6 ? "]" : "",
             port, (int)path_size, authority_end, suffix);
    esp_http_client_config_t options = {.url = endpoint, .method = HTTP_METHOD_POST,
        .common_name = client->hostname, .crt_bundle_attach = esp_crt_bundle_attach, .disable_auto_redirect = true,
        .max_authorization_retries = -1, .keep_alive_enable = true, .is_async = true,
        .buffer_size = 2048, .timeout_ms = 350, .event_handler = http_event, .user_data = client};
    client->handle = esp_http_client_init(&options);
    if (!client->handle) return ESP_ERR_NO_MEM;
    char authority[sizeof(config->base_url)];
    snprintf(authority, sizeof(authority), "%.*s", (int)(authority_end - url - 8), url + 8);
    error = esp_http_client_set_header(client->handle, "Host", authority);
    if (error == ESP_OK) error = esp_http_client_set_header(client->handle, "Content-Type", "application/json");
    if (error == ESP_OK && config->api_key[0]) {
        char auth[sizeof(config->api_key) + 7];
        snprintf(auth, sizeof(auth), "Bearer %s", config->api_key);
        error = esp_http_client_set_header(client->handle, "Authorization", auth);
        tts_config_clear(auth, sizeof(auth));
    }
    return error;
}

esp_err_t tts_http_sentence(tts_http_client_t *client, const tts_config_t *config, const char *text, unsigned speed) {
    cJSON *json = cJSON_CreateObject();
    if (!json) return ESP_ERR_NO_MEM;
    bool ok = cJSON_AddStringToObject(json, "input", text) && cJSON_AddStringToObject(json, "model", config->model) &&
              cJSON_AddStringToObject(json, "voice", config->voice) && cJSON_AddStringToObject(json, "response_format", "mp3") &&
              cJSON_AddNumberToObject(json, "speed", speed / 100.0);
    char *body = ok ? cJSON_PrintUnformatted(json) : NULL;
    cJSON_Delete(json);
    if (!body) return ESP_ERR_NO_MEM;
    client->mp3 = client->rejected = false;
    esp_err_t error = esp_http_client_set_post_field(client->handle, body, strlen(body));
    // 缓冲满时接收回调按播放速度推进，超时只计算无音频数据的间隔。
    // Ring backpressure paces the callback. Bound idle time between audio chunks.
    client->last_body_us = esp_timer_get_time();
    if (error == ESP_OK) {
        do {
            if (client->cancelled() || client->rejected || esp_timer_get_time() - client->last_body_us >= INT64_C(20000000)) {
                error = ESP_ERR_TIMEOUT;
                break;
            }
            error = esp_http_client_perform(client->handle);
            if (error == ESP_ERR_HTTP_EAGAIN) vTaskDelay(1);
        } while (error == ESP_ERR_HTTP_EAGAIN);
    }
    if (error == ESP_OK && (!client->mp3 || client->rejected || esp_http_client_get_status_code(client->handle) != 200))
        error = ESP_ERR_INVALID_RESPONSE;
    (void)esp_http_client_set_post_field(client->handle, NULL, 0);
    cJSON_free(body);
    return error;
}

void tts_http_close(tts_http_client_t *client) {
    if (client->handle) {
        char *auth = NULL;
        if (esp_http_client_get_header(client->handle, "Authorization", &auth) == ESP_OK && auth)
            tts_config_clear(auth, strlen(auth));
        esp_http_client_cleanup(client->handle);
    }
    client->handle = NULL;
}
