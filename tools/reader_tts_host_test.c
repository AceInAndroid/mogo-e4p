/* SPDX-License-Identifier: Apache-2.0 */
#include "tts_service.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { READING, SHELF, READER_PANEL_NONE, READER_PANEL_TTS, READER_PANEL_TTS_PAIR, APP_REDRAW_NONE = 0, APP_REDRAW_PAGE = 1 };
enum { UI_TTS_PLAY, UI_TTS_PREV, UI_TTS_NEXT, UI_TTS_SPEED, UI_TTS_VOICE,
       UI_TTS_TIMER, UI_TTS_ROUTE, UI_TTS_PAIR, UI_TTS_CLOSE, UI_TTS_HIDE };
static void reader_auto_turn_stop(void) {}
enum { MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_8BIT = 2, READER_HEADING_BAND_HEIGHT = 96 };
typedef int app_redraw_t;
typedef struct { int x, y, width, height; } EpdRect;
static int READER_WIDTH = 684, READER_HEIGHT = 1216;
static bool ui_rect_hit(EpdRect rect, int x, int y) {
    return x >= rect.x && y >= rect.y && x < rect.x + rect.width && y < rect.y + rect.height;
}
static void copy_text(char *out, size_t capacity, const char *text) {
    snprintf(out, capacity, "%s", text);
}
typedef struct { bool touched; } touch_t;
typedef struct { int64_t now_ms; bool user_activity, playback_activity, consumed; touch_t *touch; } app_ctx_t;
typedef struct { char *utf8; size_t len, image_count; } html_text_t;
typedef struct { html_text_t content; size_t lead_skip; } reader_chapter_t;

static struct { struct { size_t chapter, page; } position; } s_reader_session;
static bool s_tts_playing, s_tts_restart_pending, s_tts_scan_pending, s_tts_stage_attempted, s_tts_sentence_highlight;
static int s_view, s_reader_panel;
static int64_t s_tts_volume_until, s_tts_fade_until, s_tts_deadline, s_tts_restart_deadline;
static int64_t s_note_focus_until, s_stats_activity_ms;
static size_t s_tts_staged_chapter, s_tts_chapter, s_tts_cursor, s_jump_offset;
static size_t s_text_len, s_tts_device_count, s_tts_pair_page;
static unsigned s_tts_sequence, s_tts_timer, s_tts_voice;
static const char *s_text;
static reader_chapter_t s_tts_next_content;
static tts_anchor_t s_tts_staged_anchor, s_tts_anchor;
static tts_options_t s_tts_options;
static bt_audio_device_t s_tts_devices[TTS_HEADSETS_MAX];
static esp_err_t s_tts_error;

static const char chapter_text[] = "墨水屏阅读短句。";
static size_t boundary, slots, reads, applies, adopted, staged, releases, stops, fades, frees, pages, chapter_turns;
static bool low_memory, with_image, usb, drawing, service_busy;
static unsigned starts;
static tts_status_t report;
static tts_anchor_t submitted, mark;

static bool usb_storage_active(void) { return usb; }
static size_t book_chapter_count(void) { return 2; }
static EpdRect body_rect(void) { return (EpdRect){.height = 900}; }
static void lock_draw(void) { assert(!drawing); drawing = true; }
static void invalidate_prep(void) { assert(drawing); }
static void unlock_draw(void) { assert(drawing); drawing = false; }
static void book_layout_set_tts_mark(size_t start, size_t end) {
    assert(drawing);
    mark = (tts_anchor_t){s_reader_session.position.chapter, start, end};
}
static size_t book_layout_page_for_offset(size_t offset) { return boundary && offset >= boundary; }
static size_t book_layout_page_start_offset(size_t page) { return page == 1 ? boundary : 0; }
static size_t reader_page_offset(size_t page) { return book_layout_page_start_offset(page); }
static void prepare_inline_image(void) { assert(!drawing); }
static void reader_progress_note_turn(bool chapter) { if (chapter) ++chapter_turns; else ++pages; }
static size_t heap_caps_get_free_size(int caps) { assert(caps == 3); return low_memory ? 0 : 4 * 1024 * 1024; }
static size_t heap_caps_get_largest_free_block(int caps) { return heap_caps_get_free_size(caps); }
static esp_err_t reader_chapter_read(reader_chapter_t *out, size_t index, const char *anchor,
                                     size_t offset, int height, unsigned heading) {
    assert(!drawing && !out->content.utf8 && index == 1 && !anchor && offset == SIZE_MAX);
    assert(height == 900 && heading == READER_HEADING_BAND_HEIGHT);
    ++reads;
    out->content.utf8 = malloc(sizeof(chapter_text));
    assert(out->content.utf8);
    memcpy(out->content.utf8, chapter_text, sizeof(chapter_text));
    out->content.len = sizeof(chapter_text) - 1;
    out->content.image_count = with_image;
    return ESP_OK;
}
static void html_text_free(html_text_t *text) {
    if (text->utf8) { free(text->utf8); ++frees; }
    *text = (html_text_t){0};
}
static bool load_chapter(app_ctx_t *ctx, size_t chapter, size_t offset, bool last) {
    (void)ctx;
    assert(!drawing && chapter == 1 && !offset && !last);
    ++applies;
    if (s_tts_staged_chapter == chapter) {
        assert(s_tts_next_content.content.utf8);
        html_text_free(&s_tts_next_content.content);
        s_tts_staged_chapter = SIZE_MAX;
        ++adopted;
    }
    s_text = chapter_text;
    s_text_len = sizeof(chapter_text) - 1;
    s_reader_session.position.chapter = chapter;
    s_reader_session.position.page = 0;
    return true;
}
esp_err_t tts_service_start(const tts_options_t *options) {
    assert(options == &s_tts_options);
    ++starts;
    return service_busy ? ESP_ERR_INVALID_STATE : ESP_OK;
}
void tts_service_request_stop(void) { ++stops; }
bool tts_service_stop_sync(unsigned timeout) { assert(timeout <= 500); return !service_busy; }
void tts_service_poll(void) {}
tts_status_t tts_service_status(void) { return report; }
void tts_service_fade(void) { ++fades; }
bool tts_service_headsets(bt_audio_device_t *devices, size_t *count, esp_err_t *error) {
    (void)devices; (void)count; (void)error;
    return false;
}
bool tts_service_submit(tts_anchor_t anchor, const char *text) {
    assert(!drawing && text == s_text + anchor.start && anchor.end <= s_text_len);
    if (!slots) return false;
    --slots;
    submitted = anchor;
    return true;
}
bool tts_service_submit_next_chapter(tts_anchor_t anchor, const char *text) {
    assert(!drawing && anchor.chapter == 1 && text == s_tts_next_content.content.utf8 + anchor.start);
    if (!slots) return false;
    --slots;
    ++staged;
    return true;
}
esp_err_t tts_service_scan_headsets(void) { return ESP_OK; }
static int ui_tts_bar_hit(int width, int height, int x, int y) {
    assert(width == READER_WIDTH && height == READER_HEIGHT && y == 0);
    return x;
}
void tts_service_release_chapter(void) { ++releases; }

/* PRODUCTION NARRATION */

static void reset(void) {
    reader_tts_stop(false);
    s_view = READING;
    s_reader_session.position.chapter = s_reader_session.position.page = 0;
    s_text = chapter_text;
    s_text_len = sizeof(chapter_text) - 1;
    s_tts_timer = 0;
    s_tts_options = (tts_options_t){0};
    report = (tts_status_t){.active = true};
    boundary = slots = reads = applies = adopted = staged = releases = stops = fades = frees = pages = chapter_turns = 0;
    low_memory = with_image = usb = service_busy = false;
    starts = 0;
}

static void pair_pagination(app_ctx_t *ctx, int width, int height) {
    reset();
    READER_WIDTH = width;
    READER_HEIGHT = height;
    s_tts_device_count = (size_t)READER_TTS_PAIR_ROWS + 1;
    s_tts_pair_page = 0;
    s_reader_panel = READER_PANEL_TTS_PAIR;
    strcpy(s_tts_devices[READER_TTS_PAIR_ROWS].address, "001122AABBCC");
    EpdRect next = reader_tts_pair_pager(true), previous = reader_tts_pair_pager(false);
    assert(reader_tts_pair_pages() == 2 && next.y + next.height <= height);
    assert(reader_tts_pair_action(ctx, next.x, next.y) == APP_REDRAW_PAGE && s_tts_pair_page == 1);
    assert(reader_tts_pair_action(ctx, next.x, next.y) == APP_REDRAW_NONE);
    assert(reader_tts_pair_action(ctx, previous.x, previous.y) == APP_REDRAW_PAGE && s_tts_pair_page == 0);
    assert(reader_tts_pair_action(ctx, previous.x, previous.y) == APP_REDRAW_NONE);
    assert(reader_tts_pair_action(ctx, next.x, next.y) == APP_REDRAW_PAGE && s_tts_pair_page == 1);
    assert(reader_tts_pair_action(ctx, 36, height - 540 + 184) == APP_REDRAW_NONE);
    assert(reader_tts_pair_action(ctx, 36, height - 540 + 112) == APP_REDRAW_PAGE);
    assert(s_reader_panel == READER_PANEL_TTS && s_tts_options.headset);
    assert(!strcmp(s_tts_options.address, "001122AABBCC"));
    reader_tts_stop(false);
}

static void sentence_controls(app_ctx_t *ctx) {
    static const char sentences[] = "First sentence has enough words. Second sentence has enough words. Third sentence has enough words.";
    const size_t second = strlen("First sentence has enough words. ");
    const size_t third = second + strlen("Second sentence has enough words. ");
    reset();
    s_text = sentences;
    s_text_len = sizeof(sentences) - 1;
    boundary = second;
    slots = 2;
    assert(reader_tts_start(ctx, 0));
    report = (tts_status_t){.active = true, .speaking = true, .sequence = 1, .anchor = {0, 0, second - 1}};
    assert(reader_tts_tick(ctx) == APP_REDRAW_PAGE);
    report.sequence = 2;
    report.anchor = (tts_anchor_t){0, second, third - 1};
    assert(reader_tts_tick(ctx) == APP_REDRAW_PAGE);
    report.sequence = 3;
    report.anchor = (tts_anchor_t){0, third, s_text_len};
    assert(reader_tts_tick(ctx) == APP_REDRAW_PAGE);
    assert(reader_tts_action(ctx, UI_TTS_PREV, 0) == APP_REDRAW_PAGE && s_tts_anchor.start == second);
    service_busy = true;
    assert(reader_tts_action(ctx, UI_TTS_PREV, 0) == APP_REDRAW_PAGE && s_tts_anchor.start == 0);
    assert(starts == 1 && reader_tts_tick(ctx) == APP_REDRAW_NONE && s_tts_restart_pending);
    service_busy = false;
    slots = 1;
    assert(reader_tts_tick(ctx) == APP_REDRAW_PAGE && submitted.start == 0 && starts == 2);
    assert(reader_tts_action(ctx, UI_TTS_NEXT, 0) == APP_REDRAW_PAGE);
    assert(reader_tts_action(ctx, UI_TTS_NEXT, 0) == APP_REDRAW_PAGE);
    slots = 1;
    assert(reader_tts_tick(ctx) == APP_REDRAW_PAGE && submitted.start == third);
    assert(reader_tts_action(ctx, UI_TTS_PREV, 0) == APP_REDRAW_PAGE && s_tts_restart_pending);
    assert(reader_tts_action(ctx, UI_TTS_PLAY, 0) == APP_REDRAW_PAGE && !s_tts_restart_pending);
    assert(reader_tts_tick(ctx) == APP_REDRAW_NONE && !s_tts_playing);
}

static void sentence_control_boundaries(void) {
    static const char sentences[] = "  First sentence has enough words.     Second sentence has enough words.  ";
    const size_t second_page = strlen("  First sentence has enough words. ");
    const size_t second = (size_t)(strstr(sentences, "Second") - sentences);
    app_ctx_t ctx = {.now_ms = 1000};
    reset();
    s_text = sentences;
    s_text_len = sizeof(sentences) - 1;
    boundary = second_page;
    assert(reader_tts_previous_offset(2) == 2);
    assert(reader_tts_previous_offset(second) == 2);
    slots = 1;
    assert(reader_tts_start(&ctx, second) && submitted.start == second);
    assert(reader_tts_action(&ctx, UI_TTS_NEXT, 0) == APP_REDRAW_PAGE);
    assert(s_tts_anchor.start == s_text_len - 2 && s_tts_restart_pending);
    assert(reader_tts_tick(&ctx) == APP_REDRAW_PAGE && s_tts_playing);
    report.drained = true;
    assert(reader_tts_tick(&ctx) == APP_REDRAW_PAGE && s_tts_chapter == 1);

    for (unsigned scenario = 0; scenario < 4; ++scenario) {
        reset();
        ctx.now_ms = 1000;
        assert(reader_tts_start(&ctx, 0));
        assert(reader_tts_start(&ctx, 3) && s_tts_restart_pending);
        service_busy = true;
        ctx.now_ms = s_tts_restart_deadline - 1;
        assert(reader_tts_tick(&ctx) == APP_REDRAW_NONE && s_tts_restart_pending);
        ++ctx.now_ms;
        if (scenario == 1) usb = true;
        if (scenario == 2) ++s_reader_session.position.chapter;
        if (scenario == 3) s_view = SHELF;
        assert(reader_tts_tick(&ctx) == (scenario == 0 ? APP_REDRAW_PAGE : APP_REDRAW_NONE));
        assert(!s_tts_restart_pending && !s_tts_playing && starts == 1);
        assert(s_tts_error == (scenario == 0 ? ESP_ERR_INVALID_STATE : ESP_OK));
        service_busy = false;
        assert(reader_tts_tick(&ctx) == APP_REDRAW_NONE && starts == 1);
    }
}

static void pair_restart_anchor(app_ctx_t *ctx) {
    for (unsigned stale = 0; stale < 2; ++stale) {
        reset();
        s_tts_device_count = 1;
        s_tts_pair_page = 0;
        s_reader_panel = READER_PANEL_TTS_PAIR;
        strcpy(s_tts_devices[0].address, "001122AABBCC");
        s_tts_anchor = stale ? (tts_anchor_t){1, 6, 9} : (tts_anchor_t){0, 6, 6};
        slots = 1;
        assert(reader_tts_pair_action(ctx, 36, READER_HEIGHT - 540 + 112) == APP_REDRAW_PAGE);
        assert(s_tts_playing && submitted.start == (stale ? 0 : 6));
    }
}

int main(void) {
    app_ctx_t ctx = {.now_ms = 1000};
    reset();
    assert(reader_tts_action(&ctx, UI_TTS_ROUTE, 0) == APP_REDRAW_PAGE);
    assert(s_tts_scan_pending && s_reader_panel == READER_PANEL_TTS_PAIR && !s_tts_options.headset && !starts);
    reset();
    strcpy(s_tts_options.address, "001122AABBCC");
    assert(reader_tts_action(&ctx, UI_TTS_ROUTE, 0) == APP_REDRAW_PAGE && s_tts_options.headset && !s_tts_scan_pending);
    assert(reader_tts_action(&ctx, UI_TTS_ROUTE, 0) == APP_REDRAW_PAGE && !s_tts_options.headset && !s_tts_scan_pending);
    sentence_controls(&ctx);
    sentence_control_boundaries();
    pair_restart_anchor(&ctx);
    pair_pagination(&ctx, 684, 1216);
    pair_pagination(&ctx, 1216, 684);
    reset();
    boundary = 6;
    slots = 1;
    assert(reader_tts_start(&ctx, 0));
    assert(submitted.start == 0 && submitted.end == 6 && s_tts_cursor == 6);
    // An old drained snapshot cannot skip a just-queued tail on the next page.
    report.drained = true;
    slots = 1;
    ctx.user_activity = false;
    assert(reader_tts_tick(&ctx) == APP_REDRAW_NONE && !applies);
    assert(submitted.start == 6 && submitted.end == s_text_len);
    assert(ctx.playback_activity && !ctx.user_activity);
    report = (tts_status_t){.active = true, .speaking = true, .sequence = 1, .anchor = {0, 0, 6}};
    assert(reader_tts_tick(&ctx) == APP_REDRAW_PAGE && pages == 0 && mark.end == 6 && s_tts_sentence_highlight);
    report = (tts_status_t){.active = true, .speaking = true, .sequence = 2, .anchor = submitted};
    assert(reader_tts_tick(&ctx) == APP_REDRAW_PAGE && pages == 1 && mark.start == 6 && !applies && !s_tts_sentence_highlight);

    for (unsigned variant = 0; variant < 4; ++variant) {
        reset();
        low_memory = variant == 2;
        with_image = variant == 3;
        slots = 2;
        assert(reader_tts_start(&ctx, 0));
        report.speaking = true;
        assert(reader_tts_tick(&ctx) == APP_REDRAW_NONE);
        assert(reader_tts_tick(&ctx) == APP_REDRAW_NONE);
        assert(reads == (low_memory ? 0u : 1u));
        assert(staged == (variant < 2 ? 1u : 0u));
        if (variant == 1) boundary = 6;
        report = (tts_status_t){.active = true, .waiting_chapter = staged != 0, .drained = staged == 0};
        slots = 2;
        assert(reader_tts_tick(&ctx) == APP_REDRAW_PAGE && applies == 1 && chapter_turns == 1);
        assert(adopted == (variant < 2 ? 1u : 0u));
        if (variant == 1) {
            assert(!releases && stops == 1 && s_tts_restart_pending);
            report = (tts_status_t){.active = true};
            assert(reader_tts_tick(&ctx) == APP_REDRAW_PAGE && s_tts_playing);
            assert(submitted.chapter == 1 && submitted.start == 6 && submitted.end == s_text_len);
        } else {
            assert(releases == 1 && s_tts_cursor == s_text_len);
        }
        usb = true;
        assert(reader_tts_tick(&ctx) == APP_REDRAW_NONE && !s_tts_playing);
        assert(s_tts_staged_chapter == SIZE_MAX && !s_tts_next_content.content.utf8);
    }

    reset();
    slots = 2;
    assert(reader_tts_start(&ctx, 0));
    report.speaking = true;
    assert(reader_tts_tick(&ctx) == APP_REDRAW_NONE && staged == 1);
    s_tts_deadline = ctx.now_ms;
    assert(reader_tts_tick(&ctx) == APP_REDRAW_NONE && fades == 1);
    ctx.now_ms += 179;
    assert(reader_tts_tick(&ctx) == APP_REDRAW_NONE && s_tts_playing);
    ++ctx.now_ms;
    assert(reader_tts_tick(&ctx) == APP_REDRAW_PAGE && !s_tts_playing && frees == 1 && !applies);
    puts("reader_tts: PASS (UTF-8 pages, stale drained snapshots, one-shot chapter adoption, image/PSRAM fallbacks, USB and timer cleanup)");
}
