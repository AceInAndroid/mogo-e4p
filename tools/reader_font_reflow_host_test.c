/*
 * 中文：对真实字体选择分支注入重排及字体回滚失败，核对锚点、关书与持久化边界。
 * English: Inject reflow and font-rollback failures into the real font picker and verify anchoring, close and persistence boundaries.
 */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "reader_reflow.h"

#define TTF_FONT_PATH_MAX 128
#define TTF_FONT_SLOT_SYSTEM 0
#define TTF_FONT_SLOTS 4
#define ESP_OK 0
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define TAG "reader-font-test"
#define ESP_LOGW(tag, ...) log_message(__VA_ARGS__)
#define ESP_LOGI(tag, ...) log_message(__VA_ARGS__)
typedef int esp_err_t;
typedef enum { APP_REDRAW_NONE, APP_REDRAW_PAGE } app_redraw_t;
typedef struct { int unused; } app_ctx_t;
typedef struct { const char *path; } ttf_font_item_t;
typedef struct {
    int stage, err_no;
    unsigned num_tables, magic, need_bytes, largest_psram;
    char missing_tag[5];
} ttf_font_open_diag_t;
enum { READING, SHELF };
static struct { reader_position_t position; } s_reader_session;
static int s_view, s_px = 48;
static char s_font_path[TTF_FONT_PATH_MAX], active_font[TTF_FONT_PATH_MAX], saved_font[TTF_FONT_PATH_MAX];
static bool locked, prefetch_borrowed, book_open, open_fails, restore_open_fails, restore_mismatch, write_fails;
static unsigned opens, builds, failures, maps, locks, unlocks, closes, writes, saves;
static size_t span, mapped_offset, progress_offset;
static char last_log[512];

static void copy_text(char *dst, size_t cap, const char *src) { snprintf(dst, cap, "%s", src); }
static void log_message(const char *format, ...) {
    va_list args; va_start(args, format); vsnprintf(last_log, sizeof(last_log), format, args); va_end(args);
}
static const char *ttf_font_path(void) { return active_font; }
static bool ttf_font_slot_ready(int slot) { return slot == 1 || slot == 3; }
static esp_err_t ttf_font_open(const char *path) {
    ++opens;
    if (opens == 1) {
        assert(!locked && prefetch_borrowed && !strcmp(path, "target.ttf"));
        if (open_fails) return -1;
    } else {
        assert(opens == 2 && locked && !prefetch_borrowed && builds == 1 && !strcmp(path, "original.ttf"));
        if (restore_open_fails || restore_mismatch) {
            copy_text(active_font, sizeof(active_font), "fallback.ttf");
            return restore_open_fails ? -1 : ESP_OK;
        }
    }
    copy_text(active_font, sizeof(active_font), path);
    return ESP_OK;
}
static const ttf_font_open_diag_t *ttf_font_last_open_diag(void) { return NULL; }
static const char *ttf_font_open_stage_name(int stage) { (void)stage; return "test"; }
static size_t heap_caps_get_free_size(int caps) { (void)caps; return 4096; }
static size_t heap_caps_get_largest_free_block(int caps) { (void)caps; return 2048; }
static bool app_settings_book_fonts(void) { return true; }
static const char *app_settings_font_path(void) { return saved_font; }
static void app_settings_set_font_path(const char *path) {
    assert(!locked && !prefetch_borrowed && span && !closes); ++writes;
    if (!write_fails) copy_text(saved_font, sizeof(saved_font), path);
}
static void lock_draw(void) { assert(!locked); locked = true; ++locks; }
static void invalidate_prep(void) { assert(locked); prefetch_borrowed = false; }
static void unlock_draw(void) { assert(locked && !prefetch_borrowed); locked = false; ++unlocks; }
static bool reader_reflow_build(void) {
    assert(locked && !prefetch_borrowed); ++builds;
    if (failures) { --failures; span = 0; return false; }
    span = !strcmp(active_font, "target.ttf") ? 70 : 120;
    return true;
}
static size_t book_layout_page_start_offset(size_t page) { assert(!locked && span); return page * span; }
static size_t book_layout_page_for_offset(size_t offset) {
    assert(locked && !prefetch_borrowed && span); ++maps; mapped_offset = offset; return offset / span;
}
static void free_book(void) {
    assert(!locked && !prefetch_borrowed && !writes && !saves); ++closes; book_open = false; span = 0;
}
static void save_progress(void) {
    assert(!locked && !prefetch_borrowed && span && writes == 1 && !closes); ++saves;
    progress_offset = s_reader_session.position.page * span;
}

#include "reader_font_reflow.inc"

static void reset(void) {
    s_reader_session.position = (reader_position_t){7, 7}; s_view = READING;
    copy_text(active_font, sizeof(active_font), "original.ttf");
    copy_text(saved_font, sizeof(saved_font), active_font); copy_text(s_font_path, sizeof(s_font_path), active_font);
    locked = open_fails = restore_open_fails = restore_mismatch = write_fails = false;
    prefetch_borrowed = book_open = true;
    opens = builds = failures = maps = locks = unlocks = closes = writes = saves = 0;
    span = 100; mapped_offset = SIZE_MAX; progress_offset = 700; last_log[0] = 0;
}
static void assert_failed(bool lost, unsigned expected_builds) {
    assert(!locked && !prefetch_borrowed && locks == 1 && unlocks == 1 && builds == expected_builds);
    assert(!writes && !saves && progress_offset == 700 && !strcmp(saved_font, "original.ttf"));
    assert(!strcmp(s_font_path, "original.ttf") && s_reader_session.position.chapter == 7);
    assert(closes == (unsigned)lost && book_open == !lost && s_view == (lost ? SHELF : READING));
    assert(strstr(last_log, "[DIAG/FONT_SWITCH] result=reflow_fail"));
    if (lost) assert(!span && !maps && s_reader_session.position.page == 7);
    else assert(maps == 1 && mapped_offset == 700 && s_reader_session.position.page == 700 / span);
}
int main(void) {
    app_ctx_t ctx = {0}; ttf_font_item_t target = {"target.ttf"}, current = {"original.ttf"};
    reset();
    assert(select_reading_font_item(&ctx, NULL) == APP_REDRAW_NONE);
    assert(select_reading_font_item(&ctx, &current) == APP_REDRAW_NONE);
    assert(!opens && !builds && !locks && !closes && !writes && !saves && book_open && prefetch_borrowed);
    reset(); open_fails = true;
    assert(select_reading_font_item(&ctx, &target) == APP_REDRAW_NONE);
    assert(opens == 1 && !builds && !locks && !closes && !writes && !saves && book_open && prefetch_borrowed);
    assert(!strcmp(active_font, "original.ttf") && strstr(last_log, "[DIAG/FONT_SWITCH] result=open_fail"));
    for (unsigned mismatch = 0; mismatch < 2; ++mismatch) {
        reset(); write_fails = mismatch;
        assert(select_reading_font_item(&ctx, &target) == APP_REDRAW_PAGE);
        assert(!locked && !prefetch_borrowed && book_open && s_view == READING && !closes);
        assert(opens == 1 && builds == 1 && maps == 1 && locks == 1 && unlocks == 1 && writes == 1 && saves == 1);
        assert(mapped_offset == 700 && s_reader_session.position.page == 10 && progress_offset == 700);
        assert(!strcmp(s_font_path, target.path) && !strcmp(active_font, target.path));
        assert(!strcmp(saved_font, mismatch ? "original.ttf" : target.path));
        assert(strstr(last_log, mismatch ? "result=nvs_mismatch" : "result=ok"));
    }
    reset(); failures = 1;
    assert(select_reading_font_item(&ctx, &target) == APP_REDRAW_NONE);
    assert_failed(false, 2); assert(opens == 2 && !strcmp(active_font, "original.ttf"));
    reset(); failures = 2;
    assert(select_reading_font_item(&ctx, &target) == APP_REDRAW_PAGE);
    assert_failed(true, 2); assert(opens == 2);
    for (unsigned mismatch = 0; mismatch < 2; ++mismatch) {
        reset(); failures = 1; restore_open_fails = !mismatch; restore_mismatch = mismatch;
        assert(select_reading_font_item(&ctx, &target) == APP_REDRAW_PAGE);
        assert_failed(true, 1); assert(opens == 2);
    }
    reset(); active_font[0] = 0; failures = 1;
    assert(select_reading_font_item(&ctx, &target) == APP_REDRAW_PAGE);
    assert_failed(true, 1); assert(opens == 1);
    puts("PASS: real font selection, anchored rollback, failed font/layout restore, unlocked close and unchanged progress/logs");
}
