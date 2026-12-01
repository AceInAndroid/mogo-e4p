/* 中文：将只读标注快照交给存储任务，避免导出阻塞阅读界面。/ English: Give the storage worker a read-only annotation snapshot so export does not block the reader. */
#include "storage_jobs.h"
#include "book_annotation_store.h"
#include "memory_manager.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint16_t chapter;
    char title[96];
} export_title_t;

typedef struct {
    book_annotation_store_t store;
    char title[192];
    uint32_t now;
    size_t count;
    export_title_t chapters[];
} annotation_export_t;

static _Atomic bool running, completed;
static esp_err_t result;

static const char *find_title(void *context, uint16_t chapter) {
    annotation_export_t *job = context;
    size_t lo = 0, hi = job->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (job->chapters[mid].chapter < chapter) lo = mid + 1;
        else hi = mid;
    }
    return lo < job->count && job->chapters[lo].chapter == chapter && job->chapters[lo].title[0]
        ? job->chapters[lo].title : NULL;
}

static void export_task(void *context) {
    annotation_export_t *job = context;
    result = book_annotation_store_export(&job->store, job->title, job->now, find_title, job);
    mm_free(job);
    atomic_store(&completed, true);
    atomic_store(&running, false);
    vTaskDelete(NULL);
}

esp_err_t storage_jobs_export_annotations(const book_annotation_store_t *store, const char *title,
        uint32_t now, book_annotation_title_fn chapter_title, void *context) {
    if (!store || !store->opened || !title || store->count > BOOK_ANNOTATION_MAX_COUNT) return ESP_ERR_INVALID_ARG;
    if (atomic_load(&running)) return ESP_ERR_INVALID_STATE;
    size_t cursor = 0, chapters = 0;
    uint32_t last = UINT32_MAX;
    book_annotation_view_t item;
    while (book_annotation_store_next(store, &cursor, &item)) {
        if (item.header.chapter == last) continue;
        last = item.header.chapter;
        ++chapters;
    }
    size_t bytes = sizeof(annotation_export_t) + chapters * sizeof(export_title_t);
    annotation_export_t *job = mm_alloc(MM_OWNER_FILE_JOB, MM_POOL_PSRAM, bytes + store->bytes, 0, 768 * 1024);
    if (!job) return ESP_ERR_NO_MEM;
    *job = (annotation_export_t){.store = *store, .now = now};
    snprintf(job->title, sizeof(job->title), "%s", title);
    job->store.data = store->bytes ? (uint8_t *)job + bytes : NULL;
    job->store.capacity = store->bytes;
    if (store->bytes) memcpy(job->store.data, store->data, store->bytes);
    cursor = 0;
    last = UINT32_MAX;
    while (book_annotation_store_next(store, &cursor, &item)) {
        if (item.header.chapter == last) continue;
        last = item.header.chapter;
        export_title_t *entry = &job->chapters[job->count++];
        entry->chapter = last;
        const char *name = chapter_title ? chapter_title(context, last) : NULL;
        snprintf(entry->title, sizeof(entry->title), "%s", name ? name : "");
        // 章节名截断保持 UTF-8 边界。/ Truncate titles on a UTF-8 boundary.
        if (name && strlen(name) >= sizeof(entry->title)) {
            size_t end = sizeof(entry->title) - 1;
            while (end && ((unsigned char)name[end] & 0xc0) == 0x80) --end;
            entry->title[end] = '\0';
        }
    }
    atomic_store(&completed, false);
    atomic_store(&running, true);
    if (xTaskCreate(export_task, "notes_export", 5120, job, 2, NULL) != pdPASS) {
        atomic_store(&running, false);
        mm_free(job);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool storage_jobs_annotation_export_result(esp_err_t *out) {
    if (!atomic_exchange(&completed, false)) return false;
    *out = result;
    return true;
}

bool storage_jobs_annotation_export_quiesce(unsigned timeout_ms) {
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    while (atomic_load(&running)) {
        if (esp_timer_get_time() >= deadline) return false;
        vTaskDelay(1);
    }
    return true;
}
