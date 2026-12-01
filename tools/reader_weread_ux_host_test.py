#!/usr/bin/env python3
"""Host regression tests for WeRead-inspired tap zones, in-book text search,
typography controls, floating pills, auto-turn bar, and AI sheet pagination/hit geometry."""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

TEST_C = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "epdiy.h"
#include "ui_kit.h"
#include "book_reader_input.h"
#include "book_text_search.h"
#include "ui_reader_chrome.h"
#include "ui_reader_typography.h"
#include "ui_auto_turn_bar.h"
#include "ui_ai_sheet.h"
#include "ui_tts_bar.h"

/* Minimal drawing stubs for pure-geometry host verification */
void ui_fill_rect_fast(EpdRect r, uint8_t gray, uint8_t *fb) { (void)r; (void)gray; (void)fb; }
void ui_fill_round_rect(uint8_t *fb, EpdRect r, int rad, uint8_t gray) { (void)fb; (void)r; (void)rad; (void)gray; }
void ui_draw_round_rect(uint8_t *fb, EpdRect r, int rad, uint8_t gray) { (void)fb; (void)r; (void)rad; (void)gray; }
void ui_draw_control_frame(uint8_t *fb, EpdRect r, int rad, uint8_t gray) { (void)fb; (void)r; (void)rad; (void)gray; }
void ui_draw_separator(uint8_t *fb, int y, int x, int w, uint8_t gray) { (void)fb; (void)y; (void)x; (void)w; (void)gray; }
void ui_draw_icon(uint8_t *fb, int x, int y, int px, ui_icon_t icon, uint8_t gray) { (void)fb; (void)x; (void)y; (void)px; (void)icon; (void)gray; }
void ui_text_box(uint8_t *fb, EpdRect r, int px, const char *text, enum EpdFontFlags align, bool inv) { (void)fb; (void)r; (void)px; (void)text; (void)align; (void)inv; }
void epd_fill_circle(int x, int y, int r, uint8_t c, uint8_t *fb) { (void)x; (void)y; (void)r; (void)c; (void)fb; }
void epd_draw_circle(int x, int y, int r, uint8_t c, uint8_t *fb) { (void)x; (void)y; (void)r; (void)c; (void)fb; }

static bool rects_overlap(EpdRect a, EpdRect b) {
    return a.x < b.x + b.width && b.x < a.x + a.width &&
           a.y < b.y + b.height && b.y < a.y + a.height;
}

static void test_tap_zones(void) {
    EpdRect body = {24, 80, 636, 1080};
    assert(book_reader_tap_resolve(body, 684, 1216, 60, 500, 0, 1, false) == BOOK_TAP_PREV);
    assert(book_reader_tap_resolve(body, 684, 1216, 342, 500, 0, 1, false) == BOOK_TAP_TOOLS);
    assert(book_reader_tap_resolve(body, 684, 1216, 620, 500, 0, 1, false) == BOOK_TAP_NEXT);
    assert(book_reader_tap_resolve(body, 684, 1216, 300, 1145, 0, 1, false) == BOOK_TAP_PREV);
    assert(book_reader_tap_resolve(body, 684, 1216, 380, 1145, 0, 1, false) == BOOK_TAP_NEXT);
    assert(book_reader_tap_resolve(body, 684, 1216, 200, 500, 0, 0, false) == BOOK_TAP_PREV);
    assert(book_reader_tap_resolve(body, 684, 1216, 200, 500, 0, 2, false) == BOOK_TAP_TOOLS);
    assert(book_reader_tap_resolve(body, 684, 1216, 60, 500, 0, 1, true) == BOOK_TAP_NEXT);
    assert(book_reader_tap_resolve(body, 684, 1216, 620, 500, 0, 1, true) == BOOK_TAP_PREV);
    assert(book_reader_tap_resolve(body, 684, 1216, 60, 500, 3, 1, false) == BOOK_TAP_NEXT);
    assert(book_reader_tap_resolve(body, 684, 1216, 620, 500, 3, 1, false) == BOOK_TAP_NEXT);
    assert(book_reader_tap_resolve(body, 684, 1216, 342, 500, 3, 1, false) == BOOK_TAP_TOOLS);
    assert(book_reader_tap_resolve(body, 684, 1216, 342, 1145, 3, 1, false) == BOOK_TAP_NEXT);
    assert(book_reader_tap_resolve(body, 684, 1216, 342, 150, 1, 1, false) == BOOK_TAP_PREV);
    assert(book_reader_tap_resolve(body, 684, 1216, 342, 560, 1, 1, false) == BOOK_TAP_TOOLS);
    assert(book_reader_tap_resolve(body, 684, 1216, 342, 950, 1, 1, false) == BOOK_TAP_NEXT);
    EpdRect lbody = {24, 60, 1168, 564};
    assert(book_reader_tap_resolve(lbody, 1216, 684, 608, 300, 0, 1, false) == BOOK_TAP_TOOLS);
    assert(book_reader_tap_resolve(lbody, 1216, 684, 100, 300, 0, 1, false) == BOOK_TAP_PREV);
    assert(book_reader_tap_resolve(lbody, 1216, 684, 1100, 300, 0, 1, false) == BOOK_TAP_NEXT);
    assert(book_reader_is_edge_turn(body, 684, 20, 500));
    assert(book_reader_is_edge_turn(body, 684, 660, 500));
    assert(!book_reader_is_edge_turn(body, 684, 342, 500));
}

static void test_book_text_search(void) {
    book_text_search_t s;
    book_text_search_reset(&s);
    const char *ch0 = "第一段提到墨水屏阅读体验。\n第二段有 Mogo 和 mogo 两种大小写。";
    size_t n0 = book_text_search_scan_buffer(&s, 0, ch0, strlen(ch0), "mogo");
    assert(n0 == 2 && s.count == 2 && !s.truncated);
    assert(strstr(s.hits[0].snippet, "Mogo") != NULL);

    book_text_search_reset(&s);
    char repeated[4096];
    repeated[0] = 0;
    for (int i = 0; i < 100; ++i) strcat(repeated, "阅读体验测试 ");
    size_t n1 = book_text_search_scan_buffer(&s, 3, repeated, strlen(repeated), "阅读");
    assert(n1 == BOOK_TEXT_SEARCH_MAX_HITS && s.count == BOOK_TEXT_SEARCH_MAX_HITS && s.truncated);
    assert(s.hits[0].chapter == 3);
}

static void test_typography_geometry(void) {
    for (int i = 0; i < UI_TYPO_CONTROL_COUNT; ++i) {
        EpdRect a = ui_reader_typo_rect((ui_reader_typo_control_t)i);
        assert(a.width > 0 && a.height > 0 && a.x >= 0 && a.x + a.width <= 684 && a.y >= ui_reader_typo_top() && a.y + a.height <= 1216);
        assert(ui_reader_typo_hit(a.x + a.width / 2, a.y + a.height / 2) == i);
        for (int j = 0; j < i; ++j) {
            EpdRect b = ui_reader_typo_rect((ui_reader_typo_control_t)j);
            assert(!rects_overlap(a, b));
        }
    }
    EpdRect sl = ui_reader_typo_rect(UI_TYPO_SIZE_SLIDER);
    assert(ui_reader_typo_size_from_x(sl.x) == 18);
    assert(ui_reader_typo_size_from_x(sl.x + sl.width) == 90);
    int mid = ui_reader_typo_size_from_x(sl.x + sl.width / 2);
    assert(mid >= 52 && mid <= 56 && (mid % 2) == 0);
}

static void test_floating_and_auto_turn_and_tts(void) {
    const int dims[2][2] = {{684, 1216}, {1216, 684}};
    for (int d = 0; d < 2; ++d) {
        int w = dims[d][0], h = dims[d][1], bar_top = h - 120;
        // Floating pills non-overlap & return visibility gating
        for (int i = 0; i < READER_FLOAT_COUNT; ++i) {
            EpdRect r = ui_reader_floating_pill(w, bar_top, (ui_reader_float_t)i);
            assert(r.x >= 0 && r.x + r.width <= w && r.y >= 0 && r.y + r.height <= bar_top);
            assert(ui_reader_floating_hit(w, bar_top, true, r.x + r.width / 2, r.y + r.height / 2) == i);
            if (i == READER_FLOAT_RETURN)
                assert(ui_reader_floating_hit(w, bar_top, false, r.x + r.width / 2, r.y + r.height / 2) == -1);
            for (int j = 0; j < i; ++j)
                assert(!rects_overlap(r, ui_reader_floating_pill(w, bar_top, (ui_reader_float_t)j)));
        }
        // Auto-turn bar non-overlap
        for (int i = 0; i < UI_AUTO_TURN_COUNT; ++i) {
            EpdRect r = ui_auto_turn_bar_cell(w, h, (ui_auto_turn_item_t)i);
            assert(r.x >= 0 && r.x + r.width <= w && r.y >= 0 && r.y + r.height <= h);
            assert(ui_auto_turn_bar_hit(w, h, r.x + r.width / 2, r.y + r.height / 2) == i);
            for (int j = 0; j < i; ++j)
                assert(!rects_overlap(r, ui_auto_turn_bar_cell(w, h, (ui_auto_turn_item_t)j)));
        }
        // Layered TTS panel non-overlap
        for (int i = 0; i < UI_TTS_COUNT; ++i) {
            EpdRect r = ui_tts_bar_cell(w, h, i);
            assert(r.x >= 0 && r.x + r.width <= w && r.y >= 0 && r.y + r.height <= h);
            assert(ui_tts_bar_hit(w, h, r.x + r.width / 2, r.y + r.height / 2) == i);
            for (int j = 0; j < i; ++j)
                assert(!rects_overlap(r, ui_tts_bar_cell(w, h, j)));
        }
    }
}

static void test_ai_sheet(void) {
    char long_reply[4096];
    long_reply[0] = 0;
    for (int i = 0; i < 30; ++i) strcat(long_reply, "这是 AI 阅读助手生成的中文回答段落，用于验证墨水屏分页不会截断 UTF-8 字符。\n");
    size_t s0 = 0, l0 = 0, s1 = 0, l1 = 0;
    int pages = ui_ai_sheet_paginate(long_reply, 0, &s0, &l0);
    assert(pages >= 3 && s0 == 0 && l0 > 0);
    assert(((unsigned char)long_reply[s0 + l0] & 0xc0u) != 0x80u);
    (void)ui_ai_sheet_paginate(long_reply, 1, &s1, &l1);
    assert(s1 == s0 + l0 && l1 > 0);
    assert(((unsigned char)long_reply[s1 + l1] & 0xc0u) != 0x80u);

    // Hit checks for menu, loading, error, answer
    EpdRect b = ui_ai_sheet_bounds(684, 1216, UI_AI_VIEW_MENU);
    assert(ui_ai_sheet_hit(684, 1216, UI_AI_VIEW_MENU, 0, 1, 100, b.y - 10) == UI_AI_ACT_CLOSE);
    assert(ui_ai_sheet_hit(684, 1216, UI_AI_VIEW_MENU, 0, 1, 150, b.y + 200) == UI_AI_ACT_PROMPT_0);
    assert(ui_ai_sheet_hit(684, 1216, UI_AI_VIEW_MENU, 0, 1, 500, b.y + 310) == UI_AI_ACT_PROMPT_ASK);
    EpdRect bl = ui_ai_sheet_bounds(684, 1216, UI_AI_VIEW_LOADING);
    assert(ui_ai_sheet_hit(684, 1216, UI_AI_VIEW_LOADING, 0, 1, 342, bl.y + bl.height - 60) == UI_AI_ACT_CANCEL);
    EpdRect ba = ui_ai_sheet_bounds(684, 1216, UI_AI_VIEW_ANSWER);
    assert(ui_ai_sheet_hit(684, 1216, UI_AI_VIEW_ANSWER, 0, 3, 600, ba.y + ba.height - 120) == UI_AI_ACT_NEXT_PAGE);
    assert(ui_ai_sheet_hit(684, 1216, UI_AI_VIEW_ANSWER, 0, 3, 80, ba.y + ba.height - 48) == UI_AI_ACT_SAVE_NOTE);
}

int main(void) {
    test_tap_zones();
    test_book_text_search();
    test_typography_geometry();
    test_floating_and_auto_turn_and_tts();
    test_ai_sheet();
    printf("reader_weread_ux_host_test: PASS (tap_zones, search, typography, floating, auto_turn, tts, ai_sheet)\n");
    return 0;
}
"""

UI_KIT_STUB = r"""
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "epdiy.h"
#define UI_GRAY_BLACK 0x00
#define UI_GRAY_WHITE 0xF0
typedef enum {
    UI_ICON_CHEVRON_LEFT, UI_ICON_CHEVRON_RIGHT, UI_ICON_SEARCH,
    UI_ICON_BOOKMARK, UI_ICON_BOOKMARK_CHECK, UI_ICON_ELLIPSIS, UI_ICON_COUNT
} ui_icon_t;
static inline bool ui_rect_hit(EpdRect r, int x, int y) {
    return r.width > 0 && r.height > 0 && x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}
static inline EpdRect ui_inset_rect(EpdRect r, int pad) {
    return (EpdRect){r.x + pad, r.y + pad, r.width - 2 * pad, r.height - 2 * pad};
}
void ui_fill_rect_fast(EpdRect r, uint8_t gray, uint8_t *fb);
void ui_fill_round_rect(uint8_t *fb, EpdRect r, int rad, uint8_t gray);
void ui_draw_round_rect(uint8_t *fb, EpdRect r, int rad, uint8_t gray);
void ui_draw_control_frame(uint8_t *fb, EpdRect r, int rad, uint8_t gray);
void ui_draw_separator(uint8_t *fb, int y, int x, int w, uint8_t gray);
void ui_draw_icon(uint8_t *fb, int x, int y, int px, ui_icon_t icon, uint8_t gray);
void ui_text_box(uint8_t *fb, EpdRect r, int px, const char *text, enum EpdFontFlags align, bool inv);
void epd_fill_circle(int x, int y, int r, uint8_t c, uint8_t *fb);
void epd_draw_circle(int x, int y, int r, uint8_t c, uint8_t *fb);
"""

def main() -> int:
    cc = os.environ.get("CC", "/Library/Developer/CommandLineTools/usr/bin/clang")
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "test.c"
        exe = Path(tmp) / "test_bin"
        (Path(tmp) / "epdiy.h").write_text(
            "#pragma once\n"
            "#include <stdint.h>\n"
            "typedef struct { int x, y, width, height; } EpdRect;\n"
            "enum EpdFontFlags { EPD_DRAW_ALIGN_LEFT, EPD_DRAW_ALIGN_CENTER, EPD_DRAW_ALIGN_RIGHT };\n"
        )
        (Path(tmp) / "ui_kit.h").write_text(UI_KIT_STUB)
        ui_srcs = []
        for name in ("ui_reader_chrome.c", "ui_reader_typography.c", "ui_auto_turn_bar.c", "ui_ai_sheet.c", "ui_tts_bar.c"):
            dst = Path(tmp) / name
            dst.write_text((ROOT / "main" / "ui" / name).read_text())
            ui_srcs.append(str(dst))
        src.write_text(TEST_C)
        cmd = [
            cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-isysroot", "/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk",
            "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
            f"-I{tmp}",
            f"-I{ROOT / 'main' / 'book'}",
            f"-I{ROOT / 'main' / 'ui'}",
            str(src),
            str(ROOT / "main" / "book" / "book_text_search.c"),
            *ui_srcs,
            "-o", str(exe),
        ]
        subprocess.run(cmd, check=True)
        subprocess.run([str(exe)], check=True)
    return 0

if __name__ == "__main__":
    sys.exit(main())
