/* Exercise the real slot lookup and paginator with the layout suite's fake fonts. */
/* Renaming the existing test main removes its implicit return 0. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wreturn-type"
#define main book_layout_suite_main
#include "book_layout_host_test.c"
#undef main
#pragma GCC diagnostic pop
static size_t probes;
#define BOOK_LAYOUT_RUN_PROBE() (++probes)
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
    book_layout_free();
    return 0;
}
