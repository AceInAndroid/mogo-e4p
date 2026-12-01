#!/usr/bin/env python3
"""Host regression tests for WeRead-inspired tap zones, in-book text search, and AI pagination."""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

TEST_C = r"""
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "book_reader_input.h"
#include "book_text_search.h"

static void test_tap_zones(void) {
    EpdRect body = {24, 80, 636, 1080};
    // Standard 3-zone (mode 0), standard center 50%: center is [183, 501)
    assert(book_reader_tap_resolve(body, 684, 1216, 60, 500, 0, 1, false) == BOOK_TAP_PREV);
    assert(book_reader_tap_resolve(body, 684, 1216, 342, 500, 0, 1, false) == BOOK_TAP_TOOLS);
    assert(book_reader_tap_resolve(body, 684, 1216, 620, 500, 0, 1, false) == BOOK_TAP_NEXT);
    // Bottom 80px thumb strip (y >= 1136) never opens menu even in center x
    assert(book_reader_tap_resolve(body, 684, 1216, 300, 1145, 0, 1, false) == BOOK_TAP_PREV);
    assert(book_reader_tap_resolve(body, 684, 1216, 380, 1145, 0, 1, false) == BOOK_TAP_NEXT);
    // Compact (34%) vs wide (60%) center zone
    assert(book_reader_tap_resolve(body, 684, 1216, 200, 500, 0, 0, false) == BOOK_TAP_PREV);
    assert(book_reader_tap_resolve(body, 684, 1216, 200, 500, 0, 2, false) == BOOK_TAP_TOOLS);
    // RTL flips left/right
    assert(book_reader_tap_resolve(body, 684, 1216, 60, 500, 0, 1, true) == BOOK_TAP_NEXT);
    assert(book_reader_tap_resolve(body, 684, 1216, 620, 500, 0, 1, true) == BOOK_TAP_PREV);
    // One-hand mode (mode 3): both sides + bottom strip turn next, center wakes menu
    assert(book_reader_tap_resolve(body, 684, 1216, 60, 500, 3, 1, false) == BOOK_TAP_NEXT);
    assert(book_reader_tap_resolve(body, 684, 1216, 620, 500, 3, 1, false) == BOOK_TAP_NEXT);
    assert(book_reader_tap_resolve(body, 684, 1216, 342, 500, 3, 1, false) == BOOK_TAP_TOOLS);
    assert(book_reader_tap_resolve(body, 684, 1216, 342, 1145, 3, 1, false) == BOOK_TAP_NEXT);
    // Vertical mode (mode 1): top 28% prev, center wakes menu, bottom next
    assert(book_reader_tap_resolve(body, 684, 1216, 342, 150, 1, 1, false) == BOOK_TAP_PREV);
    assert(book_reader_tap_resolve(body, 684, 1216, 342, 560, 1, 1, false) == BOOK_TAP_TOOLS);
    assert(book_reader_tap_resolve(body, 684, 1216, 342, 950, 1, 1, false) == BOOK_TAP_NEXT);
    // Landscape (1216x684)
    EpdRect lbody = {24, 60, 1168, 564};
    assert(book_reader_tap_resolve(lbody, 1216, 684, 608, 300, 0, 1, false) == BOOK_TAP_TOOLS);
    assert(book_reader_tap_resolve(lbody, 1216, 684, 100, 300, 0, 1, false) == BOOK_TAP_PREV);
    assert(book_reader_tap_resolve(lbody, 1216, 684, 1100, 300, 0, 1, false) == BOOK_TAP_NEXT);
    // Edge 48px priority
    assert(book_reader_is_edge_turn(body, 684, 20, 500));
    assert(book_reader_is_edge_turn(body, 684, 660, 500));
    assert(!book_reader_is_edge_turn(body, 684, 342, 500));
}

static void test_book_text_search(void) {
    book_text_search_t s;
    book_text_search_reset(&s);
    const char *ch0 = "第一段提到墨水屏阅读体验。\n第二段有 Mogo 和 mogo 两种大小写。";
    size_t n0 = book_text_search_scan_buffer(&s, 0, ch0, strlen(ch0), "mogo");
    assert(n0 == 2);
    assert(s.count == 2);
    assert(!s.truncated);
    assert(strstr(s.hits[0].snippet, "Mogo") != NULL);

    book_text_search_reset(&s);
    char repeated[4096];
    repeated[0] = 0;
    for (int i = 0; i < 100; ++i) strcat(repeated, "阅读体验测试 ");
    size_t n1 = book_text_search_scan_buffer(&s, 3, repeated, strlen(repeated), "阅读");
    assert(n1 == BOOK_TEXT_SEARCH_MAX_HITS);
    assert(s.count == BOOK_TEXT_SEARCH_MAX_HITS);
    assert(s.truncated);
    assert(s.hits[0].chapter == 3);
}

int main(void) {
    test_tap_zones();
    test_book_text_search();
    printf("reader_weread_ux_host_test: PASS\n");
    return 0;
}
"""

def main() -> int:
    cc = os.environ.get("CC", "/Library/Developer/CommandLineTools/usr/bin/clang")
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "test.c"
        exe = Path(tmp) / "test_bin"
        stub = Path(tmp) / "epdiy.h"
        stub.write_text("typedef struct { int x, y, width, height; } EpdRect;\n")
        src.write_text(TEST_C)
        cmd = [
            cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-isysroot", "/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk",
            "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
            f"-I{tmp}",
            f"-I{ROOT / 'main' / 'book'}",
            str(src),
            str(ROOT / "main" / "book" / "book_text_search.c"),
            "-o", str(exe),
        ]
        subprocess.run(cmd, check=True)
        subprocess.run([str(exe)], check=True)
    return 0

if __name__ == "__main__":
    sys.exit(main())
