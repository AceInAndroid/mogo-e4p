/* 中文：两个固定 PSRAM 句槽单向移交，错误与取消共用交还路径。/ English: Two fixed PSRAM sentence slots move forward through ownership states with shared error and cancellation cleanup. */
#include "tts_service.h"
#include "tts_decoder.h"
#include "tts_http_client.h"
#include "audio_output.h"
#include "memory_manager.h"
#include "network_service.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <limits.h>
#include <stdatomic.h>
#include <string.h>

#define TTS_SLOTS 2u
#define TTS_SLOT_BYTES (64u * 1024u)
#define TTS_STREAM_MARGIN 8192u
#define TTS_NET_DONE 1u
#define TTS_PLAY_DONE 2u

typedef enum { SLOT_FREE, SLOT_PENDING, SLOT_FILLING, SLOT_READY } slot_state_t;
typedef struct {
    tts_anchor_t anchor;
    char text[TTS_SENTENCE_BYTES + 1];
    _Atomic unsigned state, available, consumed;
    unsigned written;
    bool next_chapter;
} tts_slot_t;

static struct {
    uint8_t *compressed;
    tts_decoder_t *decoder;
    tts_config_t config;
    tts_options_t options;
    tts_slot_t slots[TTS_SLOTS];
    unsigned submit_index;
    _Atomic unsigned played, done;
    _Atomic bool cancel, hold_next_chapter, waiting_chapter;
    _Atomic esp_err_t error;
    tts_anchor_t anchor;
    unsigned sequence;
} s_session;
static struct {
    _Atomic bool running, cancel;
    bool select;
    char address[13];
    bt_audio_device_t devices[TTS_HEADSETS_MAX];
    size_t count;
    esp_err_t error;
} s_scan;
static portMUX_TYPE s_anchor_lock = portMUX_INITIALIZER_UNLOCKED;

static bool cancelled(void) { return atomic_load(&s_session.cancel); }

static void fail(esp_err_t error) {
    if (cancelled()) return;
    esp_err_t expected = ESP_OK;
    atomic_compare_exchange_strong(&s_session.error, &expected, error);
    atomic_store(&s_session.cancel, true);
}

static void worker_done(unsigned bit) {
    atomic_fetch_or(&s_session.done, bit);
    vTaskDelete(NULL);
}

static uint8_t *slot_data(const tts_slot_t *slot) {
    return s_session.compressed + (slot - s_session.slots) * TTS_SLOT_BYTES;
}

static bool receive(void *context, const void *data, size_t length) {
    tts_slot_t *slot = context;
    if (length > UINT_MAX - slot->written) return false;
    const uint8_t *source = data;
    while (length && !cancelled()) {
        unsigned space = TTS_SLOT_BYTES - (slot->written - atomic_load(&slot->consumed));
        if (!space) { vTaskDelay(2); continue; }
        unsigned position = slot->written % TTS_SLOT_BYTES;
        unsigned count = TTS_SLOT_BYTES - position;
        if (count > space) count = space;
        if (count > length) count = (unsigned)length;
        memcpy(slot_data(slot) + position, source, count);
        slot->written += count;
        if (slot->written >= TTS_STREAM_MARGIN) atomic_store(&slot->available, slot->written);
        source += count;
        length -= count;
    }
    if (cancelled()) return false;
    return true;
}

static void network_task(void *context) {
    (void)context;
    network_lease_t lease = {0};
    tts_http_client_t client = {.receive = receive, .cancelled = cancelled};
    esp_err_t error = network_service_acquire(NETWORK_USE_TTS, &lease);
    if (error == ESP_OK && !network_service_wait_ready_cancelable(&lease, 18000, cancelled)) error = ESP_ERR_TIMEOUT;
    if (error != ESP_OK) fail(error);
    unsigned index = 0;
    while (!cancelled()) {
        tts_slot_t *slot = &s_session.slots[index % TTS_SLOTS];
        if (atomic_load(&slot->state) != SLOT_PENDING) { vTaskDelay(2); continue; }
        atomic_store(&slot->state, SLOT_FILLING);
        client.context = slot;
        for (unsigned attempt = 0; attempt < 3 && !cancelled(); ++attempt) {
            slot->written = 0;
            error = client.handle ? ESP_OK : tts_http_open(&client, &s_session.config);
            if (error == ESP_OK) error = tts_http_sentence(&client, &s_session.config, slot->text, s_session.options.speed);
            if (error == ESP_OK && slot->written) break;
            if (error == ESP_OK) error = ESP_ERR_INVALID_RESPONSE;
            tts_http_close(&client);
            // 已发布的字节可能已出声，交给界面重试以免自动重复。/ Published bytes may have played; leave replay to the UI.
            if (atomic_load(&slot->available)) break;
            for (unsigned n = 0; n < 10 && attempt < 2 && !cancelled(); ++n) vTaskDelay(2);
        }
        if (cancelled()) break;
        if (error != ESP_OK) { fail(error); break; }
        atomic_store(&slot->available, slot->written);
        atomic_store(&slot->state, SLOT_READY);
        ++index;
    }
    tts_http_close(&client);
    if (lease.active) network_service_release(&lease);
    worker_done(TTS_NET_DONE);
}

static void publish_anchor(tts_anchor_t anchor) {
    portENTER_CRITICAL(&s_anchor_lock);
    s_session.anchor = anchor;
    ++s_session.sequence;
    portEXIT_CRITICAL(&s_anchor_lock);
}

static void playback_task(void *context) {
    (void)context;
    esp_err_t error = audio_output_open(s_session.options.headset ? AUDIO_OUTPUT_HEADSET : AUDIO_OUTPUT_SPEAKER,
                                        s_session.options.address, cancelled);
    if (error != ESP_OK) fail(error);
    unsigned index = 0;
    while (!cancelled()) {
        tts_slot_t *slot = &s_session.slots[index % TTS_SLOTS];
        unsigned state = atomic_load(&slot->state);
        if (state != SLOT_FREE && slot->next_chapter && atomic_load(&s_session.hold_next_chapter)) {
            atomic_store(&s_session.waiting_chapter, true);
            vTaskDelay(2);
            continue;
        }
        atomic_store(&s_session.waiting_chapter, false);
        if (state != SLOT_READY && (state != SLOT_FILLING || !atomic_load(&slot->available))) {
            vTaskDelay(2);
            continue;
        }
        tts_decoder_reset(s_session.decoder);
        size_t offset = 0;
        bool spoke = false;
        while (!cancelled()) {
            bool ready = atomic_load(&slot->state) == SLOT_READY;
            size_t remaining = atomic_load(&slot->available) - offset;
            if (!ready && remaining < TTS_STREAM_MARGIN) { vTaskDelay(2); continue; }
            if (!remaining) break;
            size_t position = offset % TTS_SLOT_BYTES;
            size_t contiguous = TTS_SLOT_BYTES - position;
            const uint8_t *source = slot_data(slot) + position;
            size_t input = remaining;
            if (input > contiguous) {
                if (contiguous >= TTS_STREAM_MARGIN) input = contiguous;
                else {
                    // 跨环尾只拼接一个解码窗口。/ Stitch one decoder window across the wrap.
                    uint8_t *window = s_session.compressed + TTS_SLOTS * TTS_SLOT_BYTES;
                    if (input > TTS_STREAM_MARGIN) input = TTS_STREAM_MARGIN;
                    memcpy(window, source, contiguous);
                    memcpy(window + contiguous, slot_data(slot), input - contiguous);
                    source = window;
                }
            }
            const int16_t *pcm;
            size_t count;
            size_t used = tts_decoder_frame(s_session.decoder, source, input, &pcm, &count);
            if ((!ready || input < remaining) && !count) {
                // 保留下一窗口可能补齐的帧尾。/ Preserve a partial frame for the next window.
                size_t safe = input > TTS_STREAM_MARGIN / 2 ? input - TTS_STREAM_MARGIN / 2 : 0;
                if (used > safe) used = safe;
            }
            if (!used || used > input) {
                if (ready && input == remaining) break;
                vTaskDelay(2);
                continue;
            }
            offset += used;
            atomic_store(&slot->consumed, (unsigned)offset);
            if (!count) continue;
            if (!spoke) { publish_anchor(slot->anchor); spoke = true; }
            error = audio_output_write_pcm(pcm, count, cancelled);
            if (error != ESP_OK) { fail(error); break; }
        }
        if (cancelled()) break;
        if (!spoke) { fail(ESP_ERR_INVALID_RESPONSE); break; }
        // 排空句尾 DMA 才通知主循环，避免自动停止截断尾音。/ Drain sentence DMA before notifying the UI so an automatic stop cannot clip the tail.
        if ((error = audio_output_drain(cancelled)) != ESP_OK) { fail(error); break; }
        atomic_store(&slot->state, SLOT_FREE);
        atomic_store(&s_session.played, ++index);
    }
    audio_output_close();
    worker_done(TTS_PLAY_DONE);
}

static void dispose(void) {
    tts_decoder_destroy(s_session.decoder);
    s_session.decoder = NULL;
    mm_free(s_session.compressed);
    s_session.compressed = NULL;
    tts_config_clear(&s_session.config, sizeof(s_session.config));
}

esp_err_t tts_service_start(const tts_options_t *options) {
    if (!options || options->speed < 75 || options->speed > 200 || !memchr(options->address, 0, sizeof(options->address)) ||
        !memchr(options->voice, 0, sizeof(options->voice))) return ESP_ERR_INVALID_ARG;
    if (atomic_load(&s_scan.running)) return ESP_ERR_INVALID_STATE;
    tts_service_poll();
    if (s_session.compressed) return ESP_ERR_INVALID_STATE;
    esp_err_t error = tts_config_load(&s_session.config);
    if (error != ESP_OK) return error;
    if (mm_check_capacity(MM_POOL_INTERNAL, 64 * 1024 + 28 * 1024, 6144) != MM_FAIL_NONE) {
        tts_config_clear(&s_session.config, sizeof(s_session.config));
        return ESP_ERR_NO_MEM;
    }
    s_session.compressed = mm_alloc(MM_OWNER_NETWORK, MM_POOL_PSRAM, TTS_SLOTS * TTS_SLOT_BYTES + TTS_STREAM_MARGIN, 0, 800 * 1024);
    if (!s_session.compressed || !(s_session.decoder = tts_decoder_create())) { dispose(); return ESP_ERR_NO_MEM; }
    s_session.options = *options;
    if (*options->voice) strcpy(s_session.config.voice, options->voice);
    s_session.submit_index = 0;
    s_session.sequence = 0;
    s_session.anchor = (tts_anchor_t){0};
    atomic_store(&s_session.played, 0);
    atomic_store(&s_session.cancel, false);
    atomic_store(&s_session.hold_next_chapter, false);
    atomic_store(&s_session.waiting_chapter, false);
    atomic_store(&s_session.error, ESP_OK);
    atomic_store(&s_session.done, 0);
    for (unsigned i = 0; i < TTS_SLOTS; ++i) atomic_store(&s_session.slots[i].state, SLOT_FREE);
    if (xTaskCreate(network_task, "tts_net", 4096, NULL, 3, NULL) != pdPASS) {
        dispose();
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(playback_task, "tts_play", 6144, NULL, 4, NULL) != pdPASS) {
        atomic_fetch_or(&s_session.done, TTS_PLAY_DONE);
        tts_service_request_stop();
        (void)tts_service_stop_sync(500);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static bool submit(tts_anchor_t anchor, const char *text, bool next_chapter) {
    if (!s_session.compressed || cancelled() || !text || anchor.end <= anchor.start ||
        anchor.end - anchor.start > TTS_SENTENCE_BYTES) return false;
    tts_slot_t *slot = &s_session.slots[s_session.submit_index % TTS_SLOTS];
    if (atomic_load(&slot->state) != SLOT_FREE) return false;
    slot->anchor = anchor;
    slot->next_chapter = next_chapter;
    if (next_chapter) atomic_store(&s_session.hold_next_chapter, true);
    size_t size = anchor.end - anchor.start;
    memcpy(slot->text, text, size);
    slot->text[size] = '\0';
    atomic_store(&slot->available, 0);
    atomic_store(&slot->consumed, 0);
    ++s_session.submit_index;
    atomic_store(&slot->state, SLOT_PENDING);
    return true;
}

bool tts_service_submit(tts_anchor_t anchor, const char *text) { return submit(anchor, text, false); }

bool tts_service_submit_next_chapter(tts_anchor_t anchor, const char *text) {
    return !atomic_load(&s_session.hold_next_chapter) && submit(anchor, text, true);
}

void tts_service_release_chapter(void) { atomic_store(&s_session.hold_next_chapter, false); }

tts_status_t tts_service_status(void) {
    tts_status_t status = {.active = s_session.compressed && !cancelled(),
        .drained = atomic_load(&s_session.played) == s_session.submit_index,
        .error = atomic_load(&s_session.error),
        .waiting_chapter = atomic_load(&s_session.waiting_chapter) && atomic_load(&s_session.hold_next_chapter)};
    portENTER_CRITICAL(&s_anchor_lock);
    status.anchor = s_session.anchor;
    status.sequence = s_session.sequence;
    status.speaking = status.active && status.sequence && !status.drained;
    portEXIT_CRITICAL(&s_anchor_lock);
    return status;
}

static bool scan_cancelled(void) { return atomic_load(&s_scan.cancel); }

static void scan_task(void *context) {
    (void)context;
    s_scan.error = s_scan.select ? audio_output_select(s_scan.address, scan_cancelled) :
        audio_output_scan(s_scan.devices, TTS_HEADSETS_MAX, &s_scan.count, scan_cancelled);
    atomic_store(&s_scan.running, false);
    vTaskDelete(NULL);
}

static esp_err_t start_headset_task(const char *address) {
    tts_service_poll();
    if (s_session.compressed || atomic_load(&s_scan.running)) return ESP_ERR_INVALID_STATE;
    atomic_store(&s_scan.cancel, false);
    s_scan.select = address != NULL;
    if (address) strcpy(s_scan.address, address);
    atomic_store(&s_scan.running, true);
    s_scan.count = 0;
    if (xTaskCreate(scan_task, "tts_pair", 4096, NULL, 3, NULL) != pdPASS) {
        atomic_store(&s_scan.running, false);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t tts_service_scan_headsets(void) { return start_headset_task(NULL); }

esp_err_t tts_service_select_headset(const char *address) {
    if (!address || (*address && !bt_audio_address_valid(address))) return ESP_ERR_INVALID_ARG;
    return start_headset_task(address);
}

bool tts_service_headsets(bt_audio_device_t devices[TTS_HEADSETS_MAX], size_t *count, esp_err_t *error) {
    if (atomic_load(&s_scan.running)) return false;
    *count = s_scan.count;
    *error = s_scan.error;
    memcpy(devices, s_scan.devices, s_scan.count * sizeof(*devices));
    return true;
}

void tts_service_poll(void) {
    if (s_session.compressed && atomic_load(&s_session.done) == (TTS_NET_DONE | TTS_PLAY_DONE)) dispose();
}

void tts_service_request_stop(void) {
    atomic_store(&s_session.cancel, true);
    atomic_store(&s_scan.cancel, true);
}

bool tts_service_stop_sync(unsigned timeout_ms) {
    tts_service_request_stop();
    int64_t until = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    for (;;) {
        tts_service_poll();
        if (!s_session.compressed && !atomic_load(&s_scan.running)) return true;
        if (esp_timer_get_time() >= until) return false;
        vTaskDelay(1);
    }
}

void tts_service_fade(void) { audio_output_fade(); }

void tts_service_volume(int delta) { audio_output_volume(audio_output_get_volume() + delta); }
int tts_service_get_volume(void) { return audio_output_get_volume(); }
