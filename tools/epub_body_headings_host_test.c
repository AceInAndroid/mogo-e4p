/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include "esp_heap_caps.h"

static size_t probes, rejected;
static int fail_index;
static void *fixture_malloc(size_t n, int caps) {
    if (fail_index) { fail_index = 0; ++rejected; return NULL; }
    return heap_caps_malloc(n, caps);
}
#define heap_caps_malloc fixture_malloc
#define EPUB_BODY_MATCH_PROBE() (++probes)
#include "../main/book/book_epub.c"
#undef heap_caps_malloc

int ttf_font_open_mem(uint8_t *data, size_t len, const char *label) {
    (void)len; (void)label; free(data); return -1;
}
void ttf_font_close_embedded(void) {}

// Reference the original nested search, including its eligibility rule for invalid entries.
static size_t reference(nav_entry_t *nav, size_t n, const body_headings_t *found) {
    bool used[EPUB_NAV_MAX] = {false};
    size_t visits = 0;
    for (size_t j = 0; j < found->count; ++j) {
        const nav_entry_t *heading = &found->items[j];
        for (size_t i = 0; i < n; ++i) {
            ++visits;
            if (nav[i].chapter != heading->chapter || front_matter_title(nav[i].title) || used[i]) continue;
            used[i] = true;
            if (strcmp(nav[i].title, heading->title)) {
                nav[i].title = heading->title;
                nav[i].source_offset = heading->source_offset;
                nav[i].anchor = "";
            }
            break;
        }
    }
    return visits;
}

static void compare(const nav_entry_t *initial, size_t n, size_t chapters, body_headings_t found) {
    nav_entry_t *expected = malloc(n * sizeof(*expected));
    nav_entry_t *actual = malloc(n * sizeof(*actual));
    assert(expected && actual);
    memcpy(expected, initial, n * sizeof(*expected));
    size_t old = reference(expected, n, &found);
    for (int oom = 0; oom <= 1; ++oom) {
        memcpy(actual, initial, n * sizeof(*actual));
        book_epub_t book = {.count = chapters, .authored_count = n, .navigation = actual};
        probes = rejected = 0;
        fail_index = oom;
        body_headings_match(&book, &found);
        assert(rejected == (size_t)oom);
        if (!oom) {
            assert(probes == n + found.count);
            if (n >= 100) printf("%zu authored + %zu headings: nested %zu, indexed %zu\n", n, found.count, old, probes);
        }
        for (size_t i = 0; i < n; ++i) {
            assert(actual[i].chapter == expected[i].chapter && actual[i].valid == expected[i].valid);
            assert(actual[i].visible == expected[i].visible && actual[i].source_offset == expected[i].source_offset);
            assert(!strcmp(actual[i].title, expected[i].title) && !strcmp(actual[i].anchor, expected[i].anchor));
        }
        text_pool_free(&book);
    }
    free(actual); free(expected);
}

int main(void) {
    nav_entry_t nav[1000], body[1000];
    for (size_t n = 100; n <= 1000; n = n == 100 ? 500 : n * 2) {
        for (size_t i = 0; i < n; ++i) {
            nav[i] = (nav_entry_t){.chapter=i%10, .valid=true, .anchor="original", .title="Authored"};
            body[i] = (nav_entry_t){.chapter=i/(n/10), .source_offset=i+1, .title="Duplicate"};
        }
        compare(nav, n, 10, (body_headings_t){.items=body,.count=n});
    }
    nav_entry_t mixed[] = {
        {1,true,true,1,"Cover","skip"}, {2,false,false,2,"Invalid","repair"},
        {1,true,true,3,"Equal","keep"}, {1,true,false,4,"Stale","replace"},
        {2,true,true,5,"Stale","untouched"}, {0,true,false,6,"版权","skip"}
    };
    nav_entry_t headings[] = {
        {.chapter=0,.title="Absent"}, {.chapter=1,.title="Equal"}, {.chapter=1,.title="Equal",.source_offset=20},
        {.chapter=1,.title="Excess"}, {.chapter=2,.title="Replacement",.source_offset=40}
    };
    compare(mixed, 6, 3, (body_headings_t){.items=headings,.count=5});
    puts("EPUB body-heading matching and index OOM fallback passed");
    return 0;
}
