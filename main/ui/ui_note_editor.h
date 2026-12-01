/* 中文：复用系统键盘的多行单书笔记编辑器。/ English: Multiline book notes using the shared keyboard. */
#pragma once
#include "book_annotation_format.h"
#include "ui_keyboard.h"

typedef struct {
    ui_text_edit_t input;
    char text[BOOK_ANNOTATION_MAX_NOTE + 1];
    char quote[BOOK_ANNOTATION_MAX_QUOTE + 1];
    unsigned scroll;
    bool field_dirty;
} ui_note_editor_t;

typedef enum { UI_NOTE_NONE, UI_NOTE_EDITED, UI_NOTE_SAVE, UI_NOTE_CANCEL } ui_note_action_t;
void ui_note_editor_begin(ui_note_editor_t *editor, const char *quote, size_t quote_bytes, const char *note, size_t note_bytes);
void ui_note_editor_end(void);
static inline int ui_note_editor_keyboard_top(int height) { return height - 530; }
void ui_note_editor_draw(uint8_t *fb, const ui_note_editor_t *editor, int width, int height);
/// 只重绘发生变化的输入区或键盘区域。/ Paint only changed field and keyboard regions.
ui_keyboard_update_t ui_note_editor_update(uint8_t *fb, ui_note_editor_t *editor, int width, int height);
ui_note_action_t ui_note_editor_tap(ui_note_editor_t *editor, int width, int height, int x, int y, int64_t now);
bool ui_note_editor_scroll(ui_note_editor_t *editor, int width, int height, int x, int y, int direction);
