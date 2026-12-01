/* 中文：阅读器主循环持有会话，工作任务只消费有界快照。/ English: The reader loop owns the session; workers consume bounded snapshots. */
#pragma once
#include "tts_text_segmenter.h"
#include "esp_err.h"
#include "bt_audio_protocol.h"
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    unsigned speed;
    bool headset;
    char address[13];
    char voice[33];
} tts_options_t;

typedef struct {
    bool active, speaking, drained, waiting_chapter;
    esp_err_t error;
    tts_anchor_t anchor;
    unsigned sequence;
} tts_status_t;

esp_err_t tts_service_start(const tts_options_t *options);
/// 完成拷贝才返回，工作任务从不访问章节缓冲。/ Copy before returning; workers never access chapter storage.
bool tts_service_submit(tts_anchor_t anchor, const char *text);
/// 预取下章首句，只在界面交接下章后播放。/ Prefetch the next chapter but wait for the UI to adopt it before speaking.
bool tts_service_submit_next_chapter(tts_anchor_t anchor, const char *text);
void tts_service_release_chapter(void);
tts_status_t tts_service_status(void);
#define TTS_HEADSETS_MAX 16
typedef struct {
    bool headset;
    char address[13];
} tts_audio_default_t;
/// 没有有效偏好时使用外放。/ Use the speaker when no valid preference exists.
tts_audio_default_t tts_audio_default_load(void);
esp_err_t tts_audio_default_save(const tts_audio_default_t *value);
/// 异步连接，空地址切回本机模式。用 headsets 消费结果。/ Connect asynchronously or select local mode with an empty address. Consume via headsets.
esp_err_t tts_service_select_headset(const char *address);
esp_err_t tts_service_scan_headsets(void);
bool tts_service_headsets(bt_audio_device_t devices[TTS_HEADSETS_MAX], size_t *count, esp_err_t *error);
void tts_service_poll(void);
void tts_service_request_stop(void);
bool tts_service_stop_sync(unsigned timeout_ms);
void tts_service_fade(void);
void tts_service_volume(int delta);
int tts_service_get_volume(void);
