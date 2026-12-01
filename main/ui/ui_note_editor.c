/* 中文：笔记折行与命中使用同一套几何，所有状态修改留在事件回调。/ English: Shared geometry for note wrapping and hit tests, with state changes confined to events. */
#include "ui_note_editor.h"
#include "ui_kit.h"
#include <string.h>

#define NOTE_PX 26
#define NOTE_LINE_HEIGHT 43
#define NOTE_ROWS 4u

typedef struct { EpdRect box, field, cancel, save, newline; int keyboard; } note_geometry_t;

static note_geometry_t geometry(int width, int height) {
    bool landscape = width > height;
    EpdRect box = landscape ? (EpdRect){674, 24, width - 698, height - 48}
                            : (EpdRect){24, 32, width - 48, height - 570};
    int y = box.y + 174;
    return (note_geometry_t){.box = box, .field = {box.x + 20, y, box.width - 40, NOTE_LINE_HEIGHT * NOTE_ROWS},
        .cancel = {box.x + 20, y + 190, 100, 58}, .save = {box.x + box.width - 120, y + 190, 100, 58},
        .newline = {box.x + (box.width - 120) / 2, y + 190, 120, 58}, .keyboard = ui_note_editor_keyboard_top(height)};
}

static size_t row_end(const char *text, size_t start, int width) {
    char line[BOOK_ANNOTATION_MAX_NOTE + 1];
    size_t end = start;
    while (text[end] && text[end] != '\n') {
        size_t next = ui_text_edit_next(text, end);
        memcpy(line + end - start, text + end, next - end);
        line[next - start] = '\0';
        if (end > start && ui_text_fixed_width_px(NOTE_PX, line) > width) break;
        end = next;
    }
    return end;
}

static size_t next_row(const char *text, size_t end) { return end + (text[end] == '\n'); }

static unsigned caret_row(const ui_note_editor_t *editor, EpdRect field) {
    size_t start = 0;
    unsigned row = 0;
    while (editor->text[start]) {
        size_t end = row_end(editor->text, start, field.width - 16);
        if (editor->input.cursor < end || (editor->input.cursor == end &&
            (!editor->text[end] || editor->text[end] == '\n'))) break;
        start = next_row(editor->text, end);
        ++row;
    }
    return row;
}

static void reveal(ui_note_editor_t *editor, EpdRect field) {
    unsigned row = caret_row(editor, field);
    if (row < editor->scroll) editor->scroll = row;
    if (row >= editor->scroll + NOTE_ROWS) editor->scroll = row - NOTE_ROWS + 1;
}

void ui_note_editor_begin(ui_note_editor_t *editor, const char *quote, size_t quote_bytes, const char *note, size_t note_bytes) {
    memset(editor, 0, sizeof(*editor));
    if (quote_bytes) memcpy(editor->quote, quote, quote_bytes);
    if (note_bytes) memcpy(editor->text, note, note_bytes);
    ui_text_edit_init(&editor->input, editor->text, sizeof(editor->text));
    ui_keyboard_begin(&editor->input, false);
}

void ui_note_editor_end(void) { ui_keyboard_end(); }

static void draw_field(uint8_t *fb, const ui_note_editor_t *editor, EpdRect field) {
    ui_fill_rect_fast(field, UI_GRAY_WHITE, fb);
    size_t start = 0;
    for (unsigned row = 0; row < editor->scroll && editor->text[start]; ++row)
        start = next_row(editor->text, row_end(editor->text, start, field.width - 16));
    for (unsigned row = 0; row < NOTE_ROWS; ++row) {
        size_t end = row_end(editor->text, start, field.width - 16);
        char line[BOOK_ANNOTATION_MAX_NOTE + 1];
        memcpy(line, editor->text + start, end - start);
        line[end - start] = 0;
        EpdRect bounds = {field.x + 8, field.y + (int)row * NOTE_LINE_HEIGHT, field.width - 16, NOTE_LINE_HEIGHT};
        ui_text_box(fb, bounds, NOTE_PX, line, EPD_DRAW_ALIGN_LEFT, false);
        if (editor->input.cursor >= start && (editor->input.cursor < end ||
            (editor->input.cursor == end && (!editor->text[end] || editor->text[end] == '\n')))) {
            line[editor->input.cursor - start] = 0;
            int x = bounds.x + ui_text_fixed_width_px(NOTE_PX, line);
            ui_fill_rect_fast((EpdRect){x, bounds.y + 6, 2, NOTE_LINE_HEIGHT - 12}, UI_GRAY_BLACK, fb);
        }
        if (!editor->text[end]) break;
        start = next_row(editor->text, end);
    }
}

void ui_note_editor_draw(uint8_t *fb, const ui_note_editor_t *editor, int width, int height) {
    note_geometry_t g = geometry(width, height);
    ui_fill_rect_fast((EpdRect){0, 0, width, height}, UI_GRAY_WHITE, fb);
    ui_text_box(fb, (EpdRect){g.box.x + 20, g.box.y + 16, g.box.width - 40, 52}, 32,
                "写笔记", EPD_DRAW_ALIGN_LEFT, false);
    EpdRect quote = {g.box.x + 20, g.box.y + 76, g.box.width - 40, 74};
    ui_fill_rect_fast(quote, 0xd0, fb);
    ui_text_box(fb, ui_inset_rect(quote, 10), 24, editor->quote, EPD_DRAW_ALIGN_LEFT, false);
    draw_field(fb, editor, g.field);
    ui_draw_button(fb, g.cancel, "取消", false);
    ui_draw_button(fb, g.newline, "换行", false);
    ui_draw_button(fb, g.save, "保存", true);
    ui_keyboard_draw(fb, g.keyboard);
}

ui_keyboard_update_t ui_note_editor_update(uint8_t *fb, ui_note_editor_t *editor, int width, int height) {
    note_geometry_t g = geometry(width, height);
    ui_keyboard_update_t update = ui_keyboard_update_keys(fb, g.keyboard);
    if (update.field) reveal(editor, g.field);
    if (update.field || editor->field_dirty) {
        draw_field(fb, editor, g.field);
        update.area = update.area.width ? ui_rect_union(update.area, g.field) : g.field;
        update.field = true;
        update.settle = false;
        editor->field_dirty = false;
    }
    return update;
}

ui_note_action_t ui_note_editor_tap(ui_note_editor_t *editor, int width, int height, int x, int y, int64_t now) {
    note_geometry_t g = geometry(width, height);
    if (ui_rect_hit(g.cancel, x, y)) return UI_NOTE_CANCEL;
    if (ui_rect_hit(g.save, x, y)) return ui_keyboard_pending() ? UI_NOTE_NONE : UI_NOTE_SAVE;
    if (ui_rect_hit(g.newline, x, y) && !ui_keyboard_pending()) {
        if (!ui_text_edit_insert(&editor->input, "\n")) return UI_NOTE_NONE;
        reveal(editor, g.field);
        editor->field_dirty = true;
        return UI_NOTE_EDITED;
    }
    if (ui_rect_hit(g.field, x, y)) {
        unsigned row = editor->scroll + (unsigned)(y - g.field.y) / NOTE_LINE_HEIGHT;
        size_t start = 0;
        while (row-- && editor->text[start]) start = next_row(editor->text, row_end(editor->text, start, g.field.width - 16));
        size_t end = row_end(editor->text, start, g.field.width - 16), offset = start;
        char line[BOOK_ANNOTATION_MAX_NOTE + 1];
        int previous = 0;
        while (offset < end) {
            size_t next = ui_text_edit_next(editor->text, offset);
            memcpy(line + offset - start, editor->text + offset, next - offset);
            line[next - start] = 0;
            int measured = ui_text_fixed_width_px(NOTE_PX, line);
            if (x - g.field.x - 8 < previous + (measured - previous) / 2) break;
            previous = measured;
            offset = next;
        }
        ui_text_edit_place(&editor->input, offset);
        editor->field_dirty = true;
        return UI_NOTE_EDITED;
    }
    ui_keyboard_result_t result = ui_keyboard_tap(x, y, g.keyboard, now);
    return result == UI_KEYBOARD_DONE ? UI_NOTE_SAVE : result == UI_KEYBOARD_CHANGED ? UI_NOTE_EDITED : UI_NOTE_NONE;
}

bool ui_note_editor_scroll(ui_note_editor_t *editor, int width, int height, int x, int y, int direction) {
    note_geometry_t g = geometry(width, height);
    if (!ui_rect_hit(g.field, x, y)) return false;
    if (direction < 0 && editor->scroll) {
        --editor->scroll;
        editor->field_dirty = true;
        return true;
    }
    if (direction <= 0) return false;
    size_t start = 0;
    for (unsigned row = 0; row < editor->scroll + NOTE_ROWS && editor->text[start]; ++row)
        start = next_row(editor->text, row_end(editor->text, start, g.field.width - 16));
    if (!editor->text[start]) return false;
    ++editor->scroll;
    editor->field_dirty = true;
    return true;
}
