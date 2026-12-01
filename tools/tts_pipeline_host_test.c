/* 中文：驱动实际双任务与 MP3 解码，替换设备时钟、音频和网络。/ English: Exercise the production workers and MP3 decoder with host audio, network and time fixtures. */
#include "tts_service.h"
#include "tts_http_client.h"
#include "tts_decoder.h"
#include "network_service.h"
#include "memory_manager.h"
#include "audio_output.h"
#include "book_utf8.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <time.h>

static _Atomic unsigned allocations, leases, opens, requests, pcm_samples, attempts_to_fail, task_error;
static _Atomic bool deny, block_network, block_audio, fail_after_publish;
static _Atomic unsigned repetitions, transmitted;
static _Atomic bool waiting_network, writing_audio;
static unsigned char mp3[32768];
static size_t mp3_size;

int64_t esp_timer_get_time(void) {
    struct timespec t;
    assert(!clock_gettime(CLOCK_MONOTONIC, &t));
    return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}
void vTaskDelay(unsigned ms) {
    struct timespec t = {.tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000};
    nanosleep(&t, NULL);
}
typedef struct { void (*fn)(void *); void *context; } invocation_t;
static void *invoke(void *context) {
    invocation_t call = *(invocation_t *)context;
    free(context);
    call.fn(call.context);
    return NULL;
}
int xTaskCreate(void (*fn)(void *), const char *name, unsigned stack, void *ctx, unsigned priority, void *handle) {
    (void)name; (void)stack; (void)priority; (void)handle;
    unsigned expected = !strcmp(name, "tts_net") ? 1 : 2;
    if (atomic_compare_exchange_strong(&task_error, &expected, 0)) return 0;
    invocation_t *call = malloc(sizeof(*call));
    assert(call);
    *call = (invocation_t){fn, ctx};
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, invoke, call));
    assert(!pthread_detach(thread));
    return 1;
}
void vTaskDelete(void *task) { assert(!task); pthread_exit(NULL); }
mm_failure_t mm_check_capacity(mm_pool_t pool, size_t total, size_t largest) {
    assert(pool == MM_POOL_INTERNAL && total > 64000 && largest >= 6144);
    return deny ? MM_FAIL_CAPACITY : MM_FAIL_NONE;
}
void *mm_alloc(mm_owner_t owner, mm_pool_t pool, size_t bytes, size_t alignment, size_t reserve) {
    assert(owner == MM_OWNER_NETWORK && pool == MM_POOL_PSRAM && !alignment && reserve >= 768 * 1024);
    void *ptr = calloc(1, bytes);
    assert(ptr);
    ++allocations;
    return ptr;
}
bool mm_free(void *ptr) {
    if (!ptr) return false;
    free(ptr);
    assert(allocations > 0);
    --allocations;
    return true;
}
void tts_config_clear(void *data, size_t n) { memset(data, 0, n); }
esp_err_t tts_config_load(tts_config_t *config) { *config = (tts_config_t){.model = "fixture"}; return ESP_OK; }
esp_err_t network_service_acquire(network_use_t use, network_lease_t *lease) {
    assert(use == NETWORK_USE_TTS);
    lease->active = true;
    ++leases;
    return ESP_OK;
}
bool network_service_wait_ready_cancelable(network_lease_t *lease, uint32_t ms, bool (*cancel)(void)) {
    assert(lease->active && ms == 18000);
    waiting_network = true;
    while (block_network && !cancel()) vTaskDelay(1);
    waiting_network = false;
    return !cancel();
}
void network_service_release(network_lease_t *lease) { assert(lease->active && leases == 1); --leases; lease->active = false; }
esp_err_t tts_http_open(tts_http_client_t *client, const tts_config_t *config) {
    assert(!strcmp(config->model, "fixture") && !client->handle);
    client->handle = (struct esp_http_client *)client;
    ++opens;
    return ESP_OK;
}
esp_err_t tts_http_sentence(tts_http_client_t *client, const tts_config_t *config, const char *text, unsigned speed) {
    (void)config;
    assert(client->handle && (!strcmp(text, "One") || !strcmp(text, "Two") || !strcmp(text, "Next")) && speed == 100);
    unsigned request = ++requests;
    if (request <= attempts_to_fail) {
        assert(client->receive(client->context, mp3, 77));
        return ESP_FAIL;
    }
    unsigned copies = repetitions ? repetitions : 1;
    for (unsigned rep = 0; rep < copies; ++rep) {
        for (size_t i = 0; i < mp3_size; i += 407) {
            size_t n = mp3_size - i;
            if (n > 407) n = 407;
            if (!client->receive(client->context, mp3 + i, n)) {
                assert(client->cancelled());
                return ESP_FAIL;
            }
            transmitted += (unsigned)n;
        }
    }
    if (fail_after_publish) {
        size_t previous = atomic_load(&pcm_samples);
        for (unsigned i = 0; i < 7; ++i) assert(client->receive(client->context, mp3, mp3_size));
        for (unsigned i = 0; i < 250 && pcm_samples == previous; ++i) vTaskDelay(1);
        assert(pcm_samples > previous);
        return ESP_FAIL;
    }
    return ESP_OK;
}
void tts_http_close(tts_http_client_t *client) { client->handle = NULL; }
esp_err_t audio_output_open(audio_output_route_t route, const char *address, audio_output_cancel_fn cancel) {
    assert(route == AUDIO_OUTPUT_SPEAKER && !*address);
    return cancel() ? ESP_ERR_INVALID_STATE : ESP_OK;
}
esp_err_t audio_output_write_pcm(const int16_t *samples, size_t count, audio_output_cancel_fn cancel) {
    assert(samples && count > 0);
    pcm_samples += count;
    writing_audio = true;
    while (block_audio && !cancel()) vTaskDelay(1);
    writing_audio = false;
    return cancel() ? ESP_ERR_INVALID_STATE : ESP_OK;
}
esp_err_t audio_output_drain(audio_output_cancel_fn cancel) { return cancel() ? ESP_ERR_INVALID_STATE : ESP_OK; }
void audio_output_close(void) {}
void audio_output_fade(void) {}
void audio_output_volume(int value) { (void)value; }
int audio_output_get_volume(void) { return 60; }
esp_err_t audio_output_select(const char *address, audio_output_cancel_fn cancel) {
    assert(!*address || bt_audio_address_valid(address));
    return cancel() ? ESP_ERR_INVALID_STATE : ESP_OK;
}
esp_err_t audio_output_scan(bt_audio_device_t *out, size_t capacity, size_t *count, audio_output_cancel_fn cancel) {
    assert(capacity == TTS_HEADSETS_MAX);
    if (cancel()) return ESP_FAIL;
    out[0] = (bt_audio_device_t){"001122aabbcc", "fixture"};
    *count = 1;
    return ESP_OK;
}

static void segments(void) {
    const char *text = "  一二三四五六七八九十。下一句\nShort. It can merge into a longer sentence!";
    tts_anchor_t a;
    assert(tts_sentence_next(text, strlen(text), 5, 0, &a));
    assert(a.chapter == 5 && a.start == 2 && a.end == 35);
    assert(tts_sentence_next(text, strlen(text), 5, a.end, &a) && a.end == strlen(text));
    assert(!tts_sentence_next(text, strlen(text), 5, a.end, &a));
    char long_text[512] = {0};
    for (size_t i = 0; i < 160; ++i) memcpy(long_text + 3 * i, i == 29 ? "，" : "墨", 3);
    assert(tts_sentence_next(long_text, 480, 0, 0, &a) && a.end == 90);
    assert(tts_sentence_next(long_text, 480, 0, 91, &a) && a.start == 93 && a.end - a.start == 180);
    assert(tts_sentence_next("\xff\xe4\xb8x", 4, 0, 0, &a) && a.start == 3 && a.end == 4);
}

static bt_audio_event_t send_line(bt_audio_lines_t *lines, const char *s, bt_audio_device_t *out) {
    bt_audio_event_t found = BT_AUDIO_OTHER;
    for (; *s; ++s) {
        bt_audio_event_t event = bt_audio_feed(lines, (uint8_t)*s, out);
        if (event != BT_AUDIO_OTHER) found = event;
    }
    return found;
}

static void uart_protocol(void) {
    bt_audio_lines_t lines = {0};
    bt_audio_device_t device = {0};
    assert(send_line(&lines, "SET MO", NULL) == BT_AUDIO_OTHER);
    assert(send_line(&lines, "DE 2\r\n", NULL) == BT_AUDIO_TRANSMIT);
    assert(send_line(&lines, "AT+BT:001122aabbccEar\r\n", &device) == BT_AUDIO_DEVICE);
    assert(!strcmp(device.address, "001122aabbcc") && !strcmp(device.name, "Ear"));
    assert(send_line(&lines, "AT+BT:001122aabbcqEar\r\n", &device) == BT_AUDIO_OTHER);
    for (unsigned i = 0; i < 170; ++i) assert(bt_audio_feed(&lines, 'A', NULL) == BT_AUDIO_OTHER);
    assert(send_line(&lines, "SET MODE 1\r\nINQ COMPLETE\r\n", NULL) == BT_AUDIO_SCAN_DONE);
    assert(send_line(&lines, "CONNECTED DEVICE NAME: Ear\r\n", NULL) == BT_AUDIO_CONNECTED);
    assert(send_line(&lines, "CONNECT SUCCESS\r\n", NULL) == BT_AUDIO_CONNECTED);
}

static tts_status_t wait_status(bool (*condition)(tts_status_t)) {
    for (unsigned i = 0; i < 1000; ++i) {
        tts_status_t s = tts_service_status();
        if (condition(s)) return s;
        vTaskDelay(1);
    }
    assert(!"condition timed out");
    return (tts_status_t){0};
}
static bool drained(tts_status_t s) { return s.drained; }
static bool waiting_chapter(tts_status_t s) { return s.waiting_chapter; }
static bool failed(tts_status_t s) { return s.error != ESP_OK; }
static void cleanup(void) {
    assert(tts_service_stop_sync(500));
    assert(!leases && !allocations);
}

int main(int argc, char *argv[]) {
    assert(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    assert(file);
    mp3_size = fread(mp3, 1, sizeof(mp3), file);
    assert(mp3_size > 1000 && mp3_size < 4096);
    fclose(file);
    segments(); uart_protocol();
    tts_options_t options = {.speed = 100};
    deny = true;
    assert(tts_service_start(&options) == ESP_ERR_NO_MEM && !allocations && !requests);
    deny = false;
    task_error = 1;
    assert(tts_service_start(&options) == ESP_ERR_NO_MEM); cleanup();
    task_error = 2;
    assert(tts_service_start(&options) == ESP_ERR_NO_MEM); cleanup();
    block_audio = true;
    attempts_to_fail = 2;
    assert(tts_service_start(&options) == ESP_OK);
    assert(tts_service_submit((tts_anchor_t){1, 4, 7}, "One"));
    assert(tts_service_submit((tts_anchor_t){1, 7, 10}, "Two"));
    assert(!tts_service_submit((tts_anchor_t){2, 0, 4}, "Next"));
    for (unsigned i = 0; i < 1000 && requests < 4; ++i) vTaskDelay(1);
    assert(requests == 4 && opens == 3);
    block_audio = false;
    tts_status_t status = wait_status(drained);
    assert(status.sequence == 2 && status.anchor.start == 7 && pcm_samples >= 10000);
    assert(tts_service_submit_next_chapter((tts_anchor_t){2, 0, 4}, "Next"));
    status = wait_status(waiting_chapter);
    assert(status.sequence == 2 && status.anchor.chapter == 1);
    for (unsigned i = 0; i < 1000 && requests < 5; ++i) vTaskDelay(1);
    assert(requests == 5 && tts_service_status().sequence == 2);
    tts_service_release_chapter();
    status = wait_status(drained);
    assert(status.sequence == 3 && status.anchor.chapter == 2 && requests == 5 && opens == 3);
    cleanup();
    fail_after_publish = true;
    assert(tts_service_start(&options) == ESP_OK && tts_service_submit((tts_anchor_t){1, 4, 7}, "One"));
    assert(wait_status(failed).error == ESP_FAIL && requests == 6);
    cleanup();
    fail_after_publish = false;

    repetitions = 128;
    transmitted = 0;
    unsigned before = pcm_samples;
    assert(tts_service_start(&options) == ESP_OK && tts_service_submit((tts_anchor_t){1, 4, 7}, "One"));
    assert(wait_status(drained).error == ESP_OK);
    assert(transmitted == repetitions * mp3_size && transmitted > 2 * 65536);
    assert(pcm_samples - before > 128 * 1000);
    cleanup();

    // 停止时，正在等待环形缓冲空间的网络任务也必须及时退出。
    transmitted = 0;
    block_audio = true;
    assert(tts_service_start(&options) == ESP_OK && tts_service_submit((tts_anchor_t){1, 4, 7}, "One"));
    for (unsigned i = 0; i < 500 && transmitted < 65536 - 407; ++i) vTaskDelay(1);
    assert(transmitted >= 65536 - 407 && transmitted < repetitions * mp3_size);
    for (unsigned i = 0; i < 500 && !writing_audio; ++i) vTaskDelay(1);
    assert(writing_audio);
    int64_t stop_started = esp_timer_get_time();
    cleanup();
    int64_t audio_stop_us = esp_timer_get_time() - stop_started;
    assert(!writing_audio && audio_stop_us <= 500000);
    block_audio = false;
    repetitions = 0;
    block_network = true;
    assert(tts_service_start(&options) == ESP_OK);
    for (unsigned i = 0; i < 500 && !waiting_network; ++i) vTaskDelay(1);
    assert(waiting_network && leases == 1);
    stop_started = esp_timer_get_time();
    cleanup();
    int64_t network_stop_us = esp_timer_get_time() - stop_started;
    assert(!waiting_network && network_stop_us <= 500000);
    printf("Host cancellation elapsed (us): blocked audio %lld, waiting for network readiness %lld\n",
           (long long)audio_stop_us, (long long)network_stop_us);
    block_network = false;
    assert(tts_service_scan_headsets() == ESP_OK);
    size_t count;
    esp_err_t error;
    bt_audio_device_t devices[TTS_HEADSETS_MAX];
    for (unsigned i = 0; i < 500 && !tts_service_headsets(devices, &count, &error); ++i) vTaskDelay(1);
    assert(tts_service_headsets(devices, &count, &error) && count == 1 && error == ESP_OK);
    cleanup();
    // Count delivered mono frames at the board rate with the host PCM sink running unpaced.
    repetitions = 16;
    before = pcm_samples;
    unsigned request_base = requests, open_base = opens, sentences = 0;
    assert(tts_service_start(&options) == ESP_OK);
    unsigned session_allocations = allocations;
    assert(session_allocations > 0);
    while (pcm_samples - before < AUDIO_OUTPUT_RATE * 1800u) {
        for (unsigned slot = 0; slot < 2; ++slot) {
            size_t start = 3u * sentences;
            assert(tts_service_submit((tts_anchor_t){1, start, start + 3}, "One"));
            ++sentences;
        }
        status = wait_status(drained);
        assert(status.error == ESP_OK && status.sequence == sentences);
        assert(status.anchor.end == 3u * sentences && allocations == session_allocations);
        assert(leases == 1 && opens == open_base + 1 && requests == request_base + sentences);
    }
    cleanup();
    printf("Host endurance: %u PCM frames at %u Hz, %u sentences, one connection, zero outstanding allocations and leases\n",
           pcm_samples - before, AUDIO_OUTPUT_RATE, sentences);
    puts("tts_pipeline: PASS (anchors, UTF-8, UART fragments, real MP3, ring wrap/backpressure, chapter handoff, retry, cancellation and allocation failures)");
}
