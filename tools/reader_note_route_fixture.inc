/* SPDX-License-Identifier: Apache-2.0
 * Connects the production note save, location, and export routes to host storage.
 */
#include "keyboard_paint_fixture.inc"
#include "book_toc.h"
#include "ui_note_editor.h"
#include "ui_reader_chrome.h"
#include "ui_reader_dictionary.h"

#define READER_WIDTH 684
#define READER_HEIGHT 1216

typedef enum { APP_REDRAW_NONE, APP_REDRAW_PAGE, APP_REDRAW_AREA } app_redraw_t;
typedef struct { bool touched; int count, x, y; } note_touch_t;
typedef struct { int leaf; int64_t now_ms; uint8_t *fb; bool consumed, released; note_touch_t *touch; } app_ctx_t;
typedef struct { size_t chapter, byte_off; } reader_bookmark_entry_t;
typedef struct { size_t count; reader_bookmark_entry_t entries[1]; } reader_bookmarks_unbounded_t;
typedef enum { UI_GESTURE_PRESS, UI_GESTURE_TAP, UI_GESTURE_MOVE, UI_GESTURE_LONG_PRESS,
               UI_GESTURE_SWIPE_U, UI_GESTURE_SWIPE_D, UI_GESTURE_SWIPE_L, UI_GESTURE_SWIPE_R,
               UI_GESTURE_RELEASE, UI_GESTURE_CANCEL } gesture_t;
typedef struct { gesture_t type; int x0, y0, x, y; } ui_gesture_event_t;
enum { READING, SHELF, READER_PANEL_NONE, READER_PANEL_TTS };
enum { MODE_DU, MODE_GL16 };

static book_annotation_store_t s_annotations;
static book_annotation_hdr_t s_note_draft;
static ui_note_editor_t *s_note_editor;
static book_toc_tab_t s_book_center_tab;
static reader_bookmarks_unbounded_t *s_center_bookmarks;
static size_t s_center_delete;
static const char *s_text = "摘录原文";
static const size_t s_text_len = sizeof("摘录原文") - 1;
static int s_view = READING, s_px = 32;
static bool s_toolbar, s_clear_confirm, s_landscape_notice_open, s_annotation_delete_confirm;
static reader_selection_t s_dictionary_selection;
static ui_reader_dictionary_t s_dictionary_view;
static size_t s_dictionary_history_count, s_dictionary_history[8], s_dictionary_character, s_dictionary_chapter;
static int64_t s_dictionary_notice_until, s_dictionary_feedback_ms;
static const book_layout_glyph_t glyphs[] = {
    {.start = 0, .length = 3, .x = 40, .y = 240, .width = 30, .height = 36},
    {.start = 3, .length = 3, .x = 70, .y = 240, .width = 30, .height = 36},
    {.start = 6, .length = 3, .x = 40, .y = 330, .width = 30, .height = 36},
    {.start = 9, .length = 3, .x = 70, .y = 330, .width = 30, .height = 36},
};
static size_t s_note_focus_chapter, s_note_focus_page;
static void reader_auto_turn_stop(void) {}
static void reader_ai_open(bool is_sel, const char *sel, uint32_t s, uint32_t e) { (void)is_sel; (void)sel; (void)s; (void)e; }
static int64_t s_note_focus_until;
static uint32_t s_annotation_id;
static ui_reader_chrome_kind_t s_selection_chrome;
static EpdRect s_selection_anchor, s_area;
static int s_reader_panel, current_view, s_mode;
static bool s_input_settle;
static bool s_dictionary_feedback_pending, usb_active;
static char s_message[96], s_reader_notice[96];
static int64_t s_reader_notice_until;
static size_t last_offset, marked_start, marked_end;
static unsigned progress_writes;
static struct { struct { const char *title; } book; struct { size_t page, chapter; } position; }
    s_reader_session = {.book.title = "Routed"};

static void copy_text(char *out, size_t size, const char *text) { snprintf(out, size, "%s", text); }
static void set_reader_view(int view) { current_view = view; }
static int leaves(void) { return 1; }
static bool usb_storage_active(void) { return usb_active; }
static size_t book_chapter_count(void) { return 3; }
static esp_err_t book_chapter_title_cached(size_t chapter, char *out, size_t size) {
    if (chapter >= book_chapter_count()) return ESP_ERR_NOT_FOUND;
    snprintf(out, size, "Routed Chapter %zu", chapter + 1);
    return ESP_OK;
}
static bool load_chapter(app_ctx_t *ctx, size_t chapter, size_t offset, bool last_page) {
    assert(ctx && !last_page);
    s_reader_session.position.chapter = chapter;
    s_reader_session.position.page = 3;
    last_offset = offset;
    return true;
}
static void save_progress(void) { ++progress_writes; }
static void reader_tts_mark(size_t start, size_t end) { marked_start = start; marked_end = end; }
static esp_err_t bookmark_save_current(const reader_bookmarks_unbounded_t *marks) { (void)marks; abort(); }
static esp_err_t bookmark_remove_current(void) { abort(); }
static void lock_draw(void) {}
static void invalidate_prep(void) {}
static void annotations_bind(size_t chapter) { assert(chapter == s_reader_session.position.chapter); }
static void unlock_draw(void) {}
static void dictionary_cancel(void) { reader_selection_cancel(&s_dictionary_selection); }
static app_redraw_t dictionary_dismiss(void) {
    dictionary_cancel();
    if (s_note_editor) { ui_note_editor_end(); mm_free(s_note_editor); s_note_editor = NULL; }
    return APP_REDRAW_PAGE;
}
static int app_settings_system_font_size(void) { return 30; }
void ui_draw_icon(uint8_t *fb, int x, int y, int px, ui_icon_t icon, uint8_t gray) {
    assert(icon < UI_ICON_COUNT);
    ui_fill_rect_fast((EpdRect){x - px / 2, y - px / 2, px, px}, gray, fb);
}
static void ui_reader_notice_draw(uint8_t *fb, const char *text, int px) { (void)fb; assert(*text && px == 30); }

const book_layout_glyph_t *book_layout_glyphs(size_t page, size_t *count) {
    assert(page == s_reader_session.position.page);
    *count = sizeof(glyphs) / sizeof(*glyphs);
    return glyphs;
}
uint32_t book_layout_generation(void) { return 1; }
uint32_t book_layout_mark_at(size_t p, int x, int y) { (void)p; (void)x; (void)y; return 0; }
static void render(app_ctx_t *ctx, uint8_t *fb) { (void)ctx; (void)fb; }
static void reader_dictionary_cancel(void) {}
static void dictionary_query(const char *text, book_dictionary_kind_t kind) { (void)text; (void)kind; abort(); }
static void dictionary_update_next_page(void) { abort(); }
static bool reader_tts_start(app_ctx_t *ctx, size_t offset) { (void)ctx; (void)offset; abort(); }
ui_dictionary_action_t ui_reader_dictionary_action(const ui_reader_dictionary_t *view, int x, int y) {
    (void)view; (void)x; (void)y; abort();
}
EpdRect ui_reader_dictionary_selection(uint8_t *fb, const reader_selection_t *selection,
                                       const book_layout_glyph_t *g, size_t count) {
    uint32_t start, end;
    (void)fb;
    assert(reader_selection_range(selection, g, count, &start, &end));
    return (EpdRect){40, 240, 60, end > 6 ? 126 : 36};
}

#include "note_route_production.inc"

static void test_note_route(void) {
    const char *book = "/sdcard/books/routed.epub";
    assert(book_annotation_store_open(&s_annotations, book) == ESP_OK);
    note_height = READER_HEIGHT;
    s_reader_session.position.chapter = 2;
    app_ctx_t ctx = {.now_ms = 1000};
    ui_gesture_event_t hold = {.type = UI_GESTURE_LONG_PRESS, .x0 = 42, .y0 = 245};
    bool handled = false;
    assert(dictionary_gesture(&ctx, &hold, &handled) == APP_REDRAW_AREA && handled);
    assert(s_dictionary_selection.active && s_dictionary_selection.dragging);
    ui_gesture_event_t release = {.type = UI_GESTURE_RELEASE, .x = 74, .y = 336};
    assert(dictionary_gesture(&ctx, &release, &handled) == APP_REDRAW_PAGE);
    assert(!s_dictionary_selection.dragging);
    EpdRect bubble = ui_reader_chrome_bounds(s_selection_chrome, READER_WIDTH, READER_HEIGHT, s_selection_anchor);
    ui_gesture_event_t edit = {.type = UI_GESTURE_TAP, .x0 = bubble.x + bubble.width * 3 / 8,
                               .y0 = bubble.y + bubble.height / 2};
    assert(dictionary_gesture(&ctx, &edit, &handled) == APP_REDRAW_PAGE && s_note_editor);
    assert(!strcmp(s_note_editor->quote, s_text));
    assert(s_note_draft.chapter == 2 && s_note_draft.byte_start == 0 && s_note_draft.byte_end == 12);
    const int top = ui_note_editor_keyboard_top(READER_HEIGHT);
    ui_gesture_event_t save = {.type = UI_GESTURE_TAP, .x0 = 555, .y0 = 420};
    for (unsigned row = 0; row < 3; ++row) {
        for (const char *digit = "64426"; *digit; ++digit) {
            int key = *digit - '1';
            ui_gesture_event_t tap = {.type = UI_GESTURE_TAP, .x0 = 120 + key % 3 * 150,
                                      .y0 = top + 182 + key / 3 * 78};
            assert(dictionary_gesture(&ctx, &tap, &handled) == APP_REDRAW_AREA);
            assert(s_area.y >= top);
        }
        assert(dictionary_gesture(&ctx, &save, &handled) == APP_REDRAW_NONE && !s_annotations.count);
        EpdRect candidates[5];
        const size_t index = find("你好");
        assert(index < visible(0, candidates, top));
        ui_gesture_event_t pick = {.type = UI_GESTURE_TAP, .x0 = candidates[index].x + 1, .y0 = candidates[index].y + 1};
        assert(dictionary_gesture(&ctx, &pick, &handled) == APP_REDRAW_AREA);
        if (row < 2) {
            ui_gesture_event_t newline = {.type = UI_GESTURE_TAP, .x0 = 342, .y0 = 408};
            assert(dictionary_gesture(&ctx, &newline, &handled) == APP_REDRAW_AREA && s_area.height == 172);
        }
    }
    assert(!strcmp(s_note_editor->text, "你好\n你好\n你好"));
    note_touch_t touch = {.touched = true, .count = 1, .x = 600, .y = top + 192};
    ctx.touch = &touch;
    ui_gesture_event_t press = {.type = UI_GESTURE_PRESS, .x0 = touch.x, .y0 = touch.y};
    assert(dictionary_gesture(&ctx, &press, &handled) == APP_REDRAW_AREA && s_area.width < 160);
    ctx.now_ms = 1499;
    assert(note_editor_tick(&ctx) == APP_REDRAW_NONE);
    ctx.now_ms = 1500;
    assert(note_editor_tick(&ctx) == APP_REDRAW_AREA && s_mode == MODE_DU);
    assert(!strcmp(s_note_editor->text, "你好\n你好\n你"));
    ui_gesture_event_t move = {.type = UI_GESTURE_MOVE, .x0 = touch.x, .y0 = touch.y, .x = 400, .y = touch.y};
    assert(dictionary_gesture(&ctx, &move, &handled) == APP_REDRAW_AREA);
    ctx.now_ms += 120;
    assert(note_editor_tick(&ctx) == APP_REDRAW_NONE);
    ctx.touch = NULL;
    usb_active = true;
    assert(note_editor_gesture(&ctx, &save) == APP_REDRAW_AREA && s_note_editor && s_annotations.count == 0);
    assert(s_reader_notice[0]);
    ctx.now_ms = s_reader_notice_until - 1;
    assert(note_editor_tick(&ctx) == APP_REDRAW_NONE && s_reader_notice[0]);
    ++ctx.now_ms;
    assert(note_editor_tick(&ctx) == APP_REDRAW_PAGE && !s_reader_notice[0]);
    assert(reader_notice_tick(&ctx) == APP_REDRAW_NONE);
    assert(s_note_editor && !strcmp(s_note_editor->text, "你好\n你好\n你"));
    usb_active = false;
    assert(note_editor_gesture(&ctx, &save) == APP_REDRAW_PAGE && !s_note_editor && s_annotations.count == 1);
    book_annotation_store_close(&s_annotations);
    assert(book_annotation_store_open(&s_annotations, book) == ESP_OK);
    s_book_center_tab = book_toc_tab_at(300, 176);
    assert(s_book_center_tab == BOOK_TOC_NOTES);
    EpdRect row = book_toc_row_rect(0);
    assert(book_center_action(&ctx, row.x, row.y + row.height, false) == APP_REDRAW_NONE);
    assert(!progress_writes);
    assert(book_center_action(&ctx, row.x, row.y, false) == APP_REDRAW_PAGE);
    assert(current_view == READING && last_offset == 0 && progress_writes == 1);
    assert(s_note_focus_chapter == 2 && s_note_focus_page == 3 && s_note_focus_until == ctx.now_ms + 900);
    assert(marked_start == 0 && marked_end == 12);
    assert(book_center_action(&ctx, row.x, row.y, true) == APP_REDRAW_PAGE);
    assert(s_annotation_id == s_note_draft.id && s_selection_chrome == READER_CHROME_NOTE);
    assert(book_center_action(&ctx, 550, 232, false) == APP_REDRAW_PAGE && worker);
    book_annotation_store_close(&s_annotations);
    worker(worker_context);
    worker = NULL;
    esp_err_t status;
    assert(storage_jobs_annotation_export_result(&status) && status == ESP_OK && !export_allocations);
    uint8_t hash[32];
    size_t hash_len = 0;
    assert(psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)book, strlen(book), hash, sizeof(hash), &hash_len) == PSA_SUCCESS);
    char path[96], markdown[1024] = {0};
    snprintf(path, sizeof(path), "sd/notes/Routed-%02x%02x%02x%02x.md", hash[0], hash[1], hash[2], hash[3]);
    FILE *file = fopen(path, "rb");
    assert(file && fread(markdown, 1, sizeof(markdown) - 1, file) > 0 && fclose(file) == 0);
    assert(strstr(markdown, "## 第3章 Routed Chapter 3") && strstr(markdown, "> 你好\n> 你好\n> 你"));
    assert(!allocations);
    puts("Production note long press, cross-line selection, Pinyin input, held delete, save, reload, anchor and Markdown routes passed");
}
