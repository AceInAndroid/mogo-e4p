/* 中文：在真实宿主文件系统验证标注事务与恢复。/ English: Exercise annotation transactions and recovery on a real host filesystem. */
#include "book_annotation_store.h"
#include "memory_manager.h"
#include "storage_jobs.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "psa/crypto.h"
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static unsigned allocations;
static size_t last_reader_allocation;
static bool deny;
static bool deny_task;
static unsigned export_allocations;
static void *export_allocation;
static void (*worker)(void *);
static void *worker_context;
static int64_t virtual_us;

int64_t esp_timer_get_time(void) { return virtual_us; }
void vTaskDelay(unsigned ms) { virtual_us += (int64_t)ms * 1000; }
void vTaskDelete(void *task) { assert(!task); }
int xTaskCreate(void (*fn)(void *), const char *name, unsigned stack, void *data, unsigned priority, void *handle) {
    assert(!worker && !strcmp(name, "notes_export") && stack >= 4096 && priority == 2 && !handle);
    if (deny_task) return 0;
    worker = fn;
    worker_context = data;
    return 1;
}
int psa_crypto_init(void) { return PSA_SUCCESS; }
void *mm_alloc(mm_owner_t owner, mm_pool_t pool, size_t size, size_t alignment, size_t reserve) {
    assert(pool == MM_POOL_PSRAM);
    if (owner == MM_OWNER_FILE_JOB) {
        assert(!alignment && reserve == 768 * 1024 && !export_allocation);
        if (deny) return NULL;
        ++export_allocations;
        return export_allocation = malloc(size);
    }
    assert(owner == MM_OWNER_READER && size <= 64 * 1024);
    assert(!alignment && !reserve);
    if (deny) return NULL;
    last_reader_allocation = size;
    ++allocations;
    assert(allocations <= 2);
    return malloc(size);
}
bool mm_free(void *data) {
    if (data == export_allocation) {
        assert(data && export_allocations == 1);
        export_allocation = NULL;
        --export_allocations;
    } else {
        assert(allocations != 0);
        --allocations;
    }
    free(data);
    return true;
}

static void corrupt(const char *path) {
    FILE *file = fopen(path, "r+b");
    assert(file && fseek(file, -1, SEEK_END) == 0 && fputc(0xff, file) != EOF && fclose(file) == 0);
}

static const char *chapter_title(void *context, uint16_t chapter) {
    (void)context;
    return chapter == 1 ? "Early\nHeading" : NULL;
}

#include "reader_note_route_fixture.inc"

int main(void) {
    const char *book = "/sdcard/books/test.epub", *new_book = "/flash/new.epub";
    const char *root = "sd/.readpico/annotations";
    assert(mkdir("sd", 0700) == 0 && mkdir("flash", 0700) == 0);
    book_annotation_store_t store = {0};
    assert(book_annotation_store_open(&store, book) == ESP_OK && !allocations);
    book_annotation_hdr_t entry = {.chapter = 3, .byte_start = 10, .byte_end = 25, .quote_len = 3};
    deny = true;
    assert(book_annotation_store_put(&store, &entry, "abc", NULL) == ESP_ERR_NO_MEM && !entry.id);
    deny = false;
    assert(book_annotation_store_put(&store, &entry, "abc", NULL) == ESP_OK && entry.id == 1);
    assert(last_reader_allocation == 16 * 1024 && allocations == 1);
    uint8_t hash[32]; size_t hash_len = 0;
    assert(psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)book, strlen(book), hash, sizeof(hash), &hash_len) == PSA_SUCCESS);
    char hex[17], name[100], temp[100], backup[100];
    for (unsigned i = 0; i < 8; ++i) snprintf(hex + i * 2, 3, "%02x", hash[i]);
    snprintf(name, sizeof(name), "%s/%s.mgn", root, hex);
    snprintf(temp, sizeof(temp), "%s/%s.tmp", root, hex);
    snprintf(backup, sizeof(backup), "%s/%s.bak", root, hex);
    assert(access(name, F_OK) == 0);
    char quote[258];
    memset(quote, 'a', 255);
    memcpy(quote + 255, "文", 3);
    book_annotation_hdr_t second = {.chapter = 1, .byte_start = 4, .byte_end = 12, .style = BOOK_MARK_HIGHLIGHT_GRAY,
        .quote_len = sizeof(quote), .note_len = 7, .updated_s = 1800000000};
    assert(book_annotation_store_put(&store, &second, quote, "hi\nbye! ") == ESP_OK && second.id == 2 && second.quote_len == 255);
    book_annotation_view_t view;
    size_t cursor = 0;
    assert(book_annotation_store_next(&store, &cursor, &view) && view.header.id == 2);
    assert(book_annotation_store_next(&store, &cursor, &view) && view.header.id == 1);
    assert(!book_annotation_store_next(&store, &cursor, &view));
    assert(book_annotation_store_export(&store, "A/B", 1800000000, chapter_title, NULL) == ESP_OK);
    const char *note = "你好\n第二行\n第三行";
    second.note_len = strlen(note);
    assert(book_annotation_store_put(&store, &second, NULL, note) == ESP_OK);
    cursor = 0;
    assert(book_annotation_store_next(&store, &cursor, &view));
    assert(view.header.chapter == 1 && view.header.byte_start == 4 && view.header.byte_end == 12);
    assert(view.header.note_len == strlen(note) && !memcmp(view.note, note, strlen(note)));
    deny_task = true;
    assert(storage_jobs_export_annotations(&store, "Snapshot", 1800000000, chapter_title, NULL) == ESP_ERR_NO_MEM);
    assert(!export_allocations && storage_jobs_annotation_export_quiesce(0));
    deny_task = false;
    assert(storage_jobs_export_annotations(&store, "Snapshot", 1800000000, chapter_title, NULL) == ESP_OK);
    assert(storage_jobs_export_annotations(&store, "Busy", 1800000000, chapter_title, NULL) == ESP_ERR_INVALID_STATE);
    assert(!storage_jobs_annotation_export_quiesce(2));
    esp_err_t status;
    assert(!storage_jobs_annotation_export_result(&status));
    book_annotation_store_close(&store);
    assert(!allocations && export_allocations == 1 && worker);
    worker(worker_context);
    worker = NULL;
    assert(!export_allocations && storage_jobs_annotation_export_quiesce(0));
    assert(storage_jobs_annotation_export_result(&status) && status == ESP_OK);
    assert(!storage_jobs_annotation_export_result(&status));
    char snapshot_path[100], snapshot[2048] = {0};
    snprintf(snapshot_path, sizeof(snapshot_path), "sd/notes/Snapshot-%.8s.md", hex);
    FILE *snapshot_file = fopen(snapshot_path, "rb");
    assert(snapshot_file && fread(snapshot, 1, sizeof(snapshot) - 1, snapshot_file) > 0 && fclose(snapshot_file) == 0);
    assert(strstr(snapshot, "## 第2章 Early Heading") && strstr(snapshot, "> 你好\n> 第二行\n> 第三行"));
    assert(book_annotation_store_open(&store, book) == ESP_OK);
    char exported[100], text[2048] = {0};
    snprintf(exported, sizeof(exported), "sd/notes/A_B-%.8s.md", hex);
    FILE *file = fopen(exported, "rb");
    assert(file && fread(text, 1, sizeof(text) - 1, file) > 0 && fclose(file) == 0);
    const char *early = strstr(text, "## 第2章 Early Heading"), *later = strstr(text, "## 第4章");
    assert(early && later && early < later && strstr(text, "> hi\n> bye\\!") && strstr(text, "1 条笔记"));
    assert(rename(name, temp) == 0);
    book_annotation_store_close(&store);
    assert(book_annotation_store_open(&store, book) == ESP_OK && store.count == 2 && access(temp, F_OK) != 0);
    corrupt(name);
    assert(book_annotation_store_open(&store, book) == ESP_OK && store.count == 2);
    assert(book_annotation_store_remove(&store, second.id) == ESP_OK && store.count == 1);
    assert(mkdir(temp, 0700) == 0);
    entry.note_len = 3;
    assert(book_annotation_store_put(&store, &entry, NULL, "new") == ESP_FAIL && store.count == 1);
    assert(rmdir(temp) == 0);
    assert(book_annotation_store_put(&store, &entry, NULL, "new") == ESP_OK && store.count == 1);
    book_annotation_store_close(&store);
    assert(book_annotation_store_prepare_move(book, new_book) == ESP_OK);
    assert(book_annotation_store_relocate(book, new_book) == ESP_OK && !allocations);
    assert(book_annotation_store_relocate(book, new_book) == ESP_OK);
    assert(book_annotation_store_prepare_move(book, new_book) == ESP_ERR_INVALID_STATE);
    assert(access(name, F_OK) != 0 && access(backup, F_OK) != 0);
    assert(book_annotation_store_open(&store, new_book) == ESP_OK && store.count == 1);
    cursor = 0;
    assert(book_annotation_store_next(&store, &cursor, &view) && view.header.note_len == 3 && !memcmp(view.note, "new", 3));
    assert(book_annotation_store_remove(&store, entry.id) == ESP_OK && !store.count);
    for (unsigned i = 0; i < BOOK_ANNOTATION_MAX_COUNT; ++i) {
        book_annotation_hdr_t short_entry = {.byte_start = i, .byte_end = i + 1};
        assert(book_annotation_store_put(&store, &short_entry, NULL, NULL) == ESP_OK && short_entry.id == i + 3);
    }
    entry = (book_annotation_hdr_t){.byte_end = 1};
    assert(book_annotation_store_put(&store, &entry, NULL, NULL) == ESP_ERR_INVALID_SIZE);
    book_annotation_store_close(&store);
    assert(!allocations && book_annotation_store_forget(new_book) == ESP_OK);
    assert(book_annotation_store_open(&store, new_book) == ESP_OK && !store.count && !allocations);
    test_note_route();

    // 按载荷逐档扩容，任何失败都保留已发布的快照。/ Grow by payload size without changing the committed snapshot on failure.
    assert(book_annotation_store_open(&store, book) == ESP_OK && !allocations);
    char long_note[BOOK_ANNOTATION_MAX_NOTE];
    memset(long_note, 'n', sizeof(long_note));
    for (unsigned i = 0; i < 54; ++i) {
        entry = (book_annotation_hdr_t){.byte_start = i, .byte_end = i + 1, .note_len = sizeof(long_note)};
        if (i == 15) {
            uint8_t *original = store.data;
            deny = true;
            assert(book_annotation_store_put(&store, &entry, NULL, long_note) == ESP_ERR_NO_MEM);
            deny = false;
            assert(!entry.id && store.count == 15 && store.data == original && allocations == 1);
            assert(mkdir(temp, 0700) == 0);
            assert(book_annotation_store_put(&store, &entry, NULL, long_note) == ESP_FAIL);
            assert(!entry.id && store.count == 15 && store.data == original && allocations == 1);
            assert(rmdir(temp) == 0);
            assert(book_annotation_store_open(&store, book) == ESP_OK && store.count == 15);
        }
        assert(book_annotation_store_put(&store, &entry, NULL, long_note) == ESP_OK && entry.id == i + 1);
        assert(allocations == 1);
        if (i == 0) assert(last_reader_allocation == 16 * 1024);
        if (i == 15) assert(last_reader_allocation == 32 * 1024);
        if (i == 31) assert(last_reader_allocation == BOOK_ANNOTATION_MAX_FILE - sizeof(book_annotation_file_hdr_t));
    }
    entry = (book_annotation_hdr_t){.byte_end = 1, .note_len = sizeof(long_note)};
    assert(book_annotation_store_put(&store, &entry, NULL, long_note) == ESP_ERR_INVALID_SIZE);
    assert(!entry.id && store.count == 54);
    assert(book_annotation_store_open(&store, book) == ESP_OK && store.count == 54 && allocations == 1);
    cursor = 0;
    for (unsigned i = 0; i < 54; ++i) {
        assert(book_annotation_store_next(&store, &cursor, &view) && view.header.id == i + 1);
        assert(view.header.note_len == sizeof(long_note) && !memcmp(view.note, long_note, sizeof(long_note)));
    }
    book_annotation_store_close(&store);
    assert(!allocations);
    puts("MGN1 recovery, capacity, async snapshot export and migration passed");
}
