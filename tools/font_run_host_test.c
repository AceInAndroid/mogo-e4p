/* Exercise the real slot lookup and paginator with the layout suite's fake fonts. */
/* Renaming the existing test main removes its implicit return 0. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wreturn-type"
#define ttf_draw_set_runs fake_set_runs
#define main book_layout_suite_main
#include "book_layout_host_test.c"
#undef main
#undef ttf_draw_set_runs
#pragma GCC diagnostic pop
static const ttf_run_t *s_draw_runs;
static size_t s_draw_run_count;
#define s_cur_index test_slot
#include "font_draw.inc"
#undef s_cur_index

static size_t probes, visits, overflow_allocs, measured_glyphs, drawn_glyphs, expected_runs;
static bool reject_overflow, checked_fonts;

#include "esp_heap_caps.h"
static void *checked_realloc(void *p, size_t bytes, int caps) {
    assert(s_draw_runs == NULL);
    if (!p && bytes == 128 * sizeof(ttf_run_t)) {
        ++overflow_allocs;
        if (reject_overflow) return NULL;
    }
    return heap_caps_realloc(p, bytes, caps);
}

// The two glyphs have distinct advances, making both slot and wrap errors observable.
static int checked_width(int px, const char *glyph) {
    if (checked_fonts && (!strcmp(glyph, "甲") || !strcmp(glyph, "乙"))) {
        assert(ttf_font_selected() == (strcmp(glyph, "甲") != 0));
        ++measured_glyphs;
    }
    return ttf_text_width_px(px, glyph);
}

static void check_draw_slots(const char *text) {
    if (!checked_fonts) return;
    assert(s_draw_runs && s_draw_run_count == expected_runs);
    assert(strlen(text) == 3 * expected_runs);
    for (size_t i = 0; i < expected_runs; ++i) {
        const char *glyph = text + 3 * i;
        assert(s_draw_runs[i].offset == 3 * i);
        assert(!memcmp(glyph, "甲", 3) || !memcmp(glyph, "乙", 3));
        run_apply(3 * i);
        assert(ttf_font_selected() == (memcmp(glyph, "甲", 3) != 0));
        ++drawn_glyphs;
    }
}

#define BOOK_LAYOUT_RUN_PROBE() (++probes)
#define BOOK_LAYOUT_LINE_RUN_PROBE() (++visits)
#define heap_caps_realloc checked_realloc
#define ttf_text_width_px checked_width
#define ttf_draw_text_px_observed(f,x,y,p,t,...) (check_draw_slots(t), ttf_draw_text_px_observed(f,x,y,p,t,__VA_ARGS__))
#define ttf_draw_text_px_fitted_observed(f,x,y,p,t,...) (check_draw_slots(t), ttf_draw_text_px_fitted_observed(f,x,y,p,t,__VA_ARGS__))
#define ttf_draw_text_px_vertical_observed(f,x,y,p,t,...) (check_draw_slots(t), ttf_draw_text_px_vertical_observed(f,x,y,p,t,__VA_ARGS__))
#include "../main/book/book_layout.c"

static void lookup_edges(void) {
    const html_run_t runs[] = {{0, 1, 1}, {2, 1, 1}, {2, 1, 2}, {6, 1, 3}, {0, 1, 1}};
    blk_t block = {.offset = 10, .run_first = 1, .run_count = 3};
    s_blocks = &block;
    s_block_count = 1;
    book_layout_set_runs(runs, 5);
    assert(slot_at(9) == 0 && slot_at(11) == 0);
    assert(slot_at(12) == 2 && slot_at(15) == 2 && slot_at(16) == 3 && slot_at(22) == 3);
    book_layout_set_runs(runs, 3);  // Slice ends in the middle of the declared runs.
    assert(slot_at(22) == 2);
    block.run_count = 0;
    assert(slot_at(22) == 0);
    block.run_count = 1;
    assert(slot_at(12) == 1);
    block.run_first = 3;
    assert(slot_at(22) == 0);
    block.run_first = 1;
    book_layout_set_book_styles(false);
    assert(slot_at(12) == 0);
    book_layout_set_book_styles(true);
    book_layout_set_runs(NULL, 0);
    assert(slot_at(12) == 0);
    book_layout_set_runs(runs, 5);
    s_block_count = 0;
    assert(slot_at(12) == 0);
    s_blocks = NULL;
    book_layout_set_runs(NULL, 0);
}

static void line_table_edges(void) {
    // Nonzero block and run origins. The empty switch at 6 is superseded by the next run.
    const html_run_t runs[] = {{0, 3, 2}, {0, 6, 1}, {6, 0, 2}, {6, 3, 3}, {9, 6, 1}};
    blk_t block = {.offset = 21, .len = 15, .run_first = 1, .run_count = 4};
    book_layout_set_runs(runs, 5);
    assert(line_runs_build(&block, 24, 33));
    assert(s_line_run_count == 3);
    assert(s_line_runs[0].offset == 0 && s_line_runs[0].slot == 1);
    assert(s_line_runs[1].offset == 3 && s_line_runs[1].slot == 3);
    assert(s_line_runs[2].offset == 6 && s_line_runs[2].slot == 1);
    assert(line_runs_build(&block, 27, 30));
    assert(s_line_run_count == 1 && s_line_runs[0].offset == 0 && s_line_runs[0].slot == 3);
    book_layout_set_runs(NULL, 0);
}

static void dense_pages(size_t n, bool vertical) {
    enum { pages = 3, max_runs = 128 * pages };
    html_run_t runs[max_runs];
    char text[max_runs * 3 + 1];
    size_t count = n * pages;
    for (size_t i = 0; i < count; ++i) {
        memcpy(text + 3 * i, i % 2 ? "乙" : "甲", 3);
        // Slot 3 is unavailable. Both measurement and drawing must use system for 甲.
        runs[i] = (html_run_t){3 * i, 3, i % 2 ? 1 : 3};
    }
    text[3 * count] = 0;
    blk_t block = {.len = 3 * count, .run_count = count, .image = -1};
    int span = (int)(10 * n + 10 * ((n + 1) / 2));
    EpdRect box = vertical ? (EpdRect){0,0,15,span} : (EpdRect){0,0,span,15};
    book_layout_set_vertical(vertical);
    book_layout_set_runs(runs, count);
    checked_fonts = true;
    expected_runs = n;
    size_t before = overflow_allocs, measured_before = measured_glyphs;
    assert(book_layout_build_blocks(text, block.len, &block, 1, box, 10));
    assert(measured_glyphs - measured_before >= count);
    assert(overflow_allocs - before == (n > 64));
    assert(book_layout_page_count() == pages);
    size_t anchor = 3 * n + 2;
    size_t jumps[] = {0, 1, 2, book_layout_page_for_offset(anchor)};
    assert(jumps[3] == 1);
    before = overflow_allocs;
    for (size_t j = 0; j < sizeof(jumps)/sizeof(*jumps); ++j) {
        size_t page = jumps[j], start = 3 * n * page;
        assert(book_layout_page_start_offset(page) == start);
        assert(book_layout_page_for_offset(start + 3 * n - 1) == page);
        uint8_t fb = 0;
        drawn[0] = 0;
        size_t drew_before = drawn_glyphs;
        book_layout_draw_page(&fb, page, box, 10);
        assert(drawn_glyphs - drew_before == n && !s_draw_runs);
        assert(strlen(drawn) == 3 * n && !memcmp(drawn, text + start, 3 * n));
    }
    assert(before == overflow_allocs);
    if (n > 64) {
        EpdRect narrow = vertical ? (EpdRect){0,0,15,60} : (EpdRect){0,0,60,15};
        assert(book_layout_build_blocks(text, block.len, &block, 1, narrow, 10));
        size_t saved_page = book_layout_page_for_offset(anchor);
        size_t saved_start = book_layout_page_start_offset(saved_page);
        assert(saved_start == anchor / 12 * 12);
        reject_overflow = true;
        assert(!book_layout_build_blocks(text, block.len, &block, 1, box, 10));
        assert(overflow_allocs == before + 1 && !book_layout_page_count() && !s_draw_runs);
        assert(book_layout_build_blocks(text, block.len, &block, 1, narrow, 10));
        assert(book_layout_page_for_offset(anchor) == saved_page);
        assert(book_layout_page_start_offset(saved_page) == saved_start);
        expected_runs = 4;
        uint8_t restored_fb = 0;
        drawn[0] = 0;
        book_layout_draw_page(&restored_fb, saved_page, narrow, 10);
        assert(strlen(drawn) == 12 && !memcmp(drawn, text + saved_start, 12));
        expected_runs = n;
        reject_overflow = false;
        assert(book_layout_build_blocks(text, block.len, &block, 1, box, 10));
        size_t restored = book_layout_page_for_offset(anchor);
        assert(restored == 1 && book_layout_page_start_offset(restored) == 3 * n);
        uint8_t fb = 0;
        drawn[0] = 0;
        book_layout_draw_page(&fb, restored, box, 10);
        assert(strlen(drawn) == 3 * n && !memcmp(drawn, text + 3 * n, 3 * n));
    }
    checked_fonts = false;
    book_layout_free();
    book_layout_set_runs(NULL, 0);
}

int main(void) {
    lookup_edges();
    probes = 0;
    enum { count = 1024 };
    html_run_t runs[count];
    blk_t block = {.offset = 9, .len = count * 3, .run_count = count, .image = -1};
    s_blocks = &block;
    s_block_count = 1;
    for (size_t i = 0; i < count; ++i)
        runs[i] = (html_run_t){.offset = i * 3, .len = 3, .slot = i % 2};
    book_layout_set_runs(runs, count);
    size_t worst = 0;
    for (size_t i = 0; i < block.len; ++i) {
        size_t before = probes;
        assert(slot_at(block.offset + i) == (i / 3) % 2);
        if (probes - before > worst) worst = probes - before;
    }
    printf("%zu lookups, %zu run-offset comparisons, worst %zu\n", block.len, probes, worst);

    assert(worst > 0 && worst <= 11);

    char text[count * 3 + 1];
    for (size_t i = 0; i < count; ++i) memcpy(text + 3 * i, "甲", 3);
    text[count * 3] = 0;
    block.offset = 0;
    test_slot_ready_mask |= 2u;
    test_slot_advance[1] = 10;
    book_layout_set_first_line_indent(0);
    probes = 0;
    assert(book_layout_build_blocks(text, strlen(text), &block, 1, (EpdRect){0,0,60,15}, 10));
    printf("%zu pages, %zu pagination comparisons\n", book_layout_page_count(), probes);
    assert(book_layout_page_count() == count / 4);
    for (size_t page = 0; page < book_layout_page_count(); ++page)
        assert(book_layout_page_start_offset(page) == page * 12);
    assert(visits > 0 && visits <= 5000);
    size_t pagination_visits = visits;
    probes = visits = 0;
    for (size_t page = 0; page < 256; ++page)
        assert(line_runs_build(&block, page * 12, (page + 1) * 12));
    printf("256 line tables: %zu binary comparisons + %zu candidates = %zu accesses\n",
           probes, visits, probes + visits);
    assert(probes && visits && probes + visits <= 5000);
    visits = 0;
    uint8_t fb = 0;
    for (size_t page = 0; page < 256; ++page) book_layout_draw_page(&fb, page, s_rect, 10);
    assert(visits && visits <= 5000);
    printf("candidate visits via pagination %zu, via drawing %zu\n", pagination_visits, visits);
    book_layout_free();
    line_table_edges();
    const size_t cases[] = {63, 64, 65, 128};
    for (int vertical = 0; vertical <= 1; ++vertical)
        for (size_t i = 0; i < sizeof(cases)/sizeof(*cases); ++i) dense_pages(cases[i], vertical);
    printf("8 orientation/size cases, 4 overflow failures recovered, %zu measured and %zu drawn glyphs checked\n",
           measured_glyphs, drawn_glyphs);
    return 0;
}
