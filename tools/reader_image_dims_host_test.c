/* SPDX-License-Identifier: Apache-2.0
 * Exercise the production image toggle, EPUB probe and block paginator together. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "book_epub.h"
#include "book_layout.h"
#include "zip_reader.h"

static book_epub_t *book;
static unsigned probes[4], locked_probes, full_reads;
static bool locked, hidden, vertical;
static char *s_images[] = {"pic.png", "pic.png", "wrapper.svg", "missing.png"};
static const char *s_text = "I\nI\nI\nI";
static blk_t s_blocks[4];
static size_t s_image_count = 4, s_block_count = 4, s_jump_offset;
static struct { struct {size_t chapter, page;} position; } s_reader_session;
static char s_reader_notice[64];
static int s_reader_notice_until;
static bool s_reader_footer_pending, s_reader_image_refresh_pending, s_reader_footer_strong, s_water_turn_pending;
typedef int app_ctx_t, app_redraw_t, reader_reflow_result_t;
enum {APP_REDRAW_NONE, APP_REDRAW_PAGE, READER_REFLOW_APPLIED, READER_REFLOW_LAYOUT_LOST};
#define app_settings_reader_hide_images() hidden
#define app_settings_book_vertical() vertical
#define app_settings_reader_statusbar() false
#define app_settings_book_styles() false
#define vTaskDelay(n) ((void)(n))
#define invalidate_prep() ((void)0)
#define reader_reflow_context() NULL
#define reader_reflow_redraw(r) (r)
#define copy_text(out,n,in) snprintf(out,n,"%s",in)
#define esp_timer_get_time() 0
#define release_page_images() ((void)0)
#define prepare_inline_image() ((void)0)
#define save_progress() ((void)0)
static void lock_draw(void) { assert(!locked); locked = true; }
static void unlock_draw(void) { assert(locked); locked = false; }
void ttf_font_close_embedded(void) {}
int ttf_font_open_mem(uint8_t *data, size_t len, const char *label) {
    (void)len; (void)label; free(data); return -1;
}
esp_err_t zip_extract(zip_reader_t *zip, int index, void *dst, size_t cap);
esp_err_t counted_extract(zip_reader_t *zip, int index, void *dst, size_t cap) {
    if (strstr(zip_entry_name(zip, index), "wrapper.svg")) ++full_reads;
    return zip_extract(zip,index,dst,cap);
}
static esp_err_t book_chapter_image_dimensions(size_t chapter, const char *name, unsigned *w, unsigned *h) {
    for (size_t i=0; i<s_image_count; ++i) if (name == s_images[i]) { ++probes[i]; break; }
    locked_probes += locked;
    return book_epub_image_dimensions(book,chapter,name,w,h);
}
static int reader_reflow_option_locked(void *ctx, int kind, bool previous, size_t off) {
    (void)ctx; (void)off; assert(kind==1 && locked); hidden = !previous;
    book_layout_set_images_visible(!hidden);
    assert(book_layout_build_blocks(s_text,strlen(s_text),s_blocks,4,(EpdRect){0,0,80,60},10));
    return READER_REFLOW_APPLIED;
}
#include "image_option.inc"
int main(int argc, char **argv) {
    assert(argc==2 && book_epub_open(argv[1],&book)==ESP_OK);
    // Distinct names identify the cached and uncached block separately in the counters.
    s_images[0]="./pic.png";
    for(int mode=0;mode<2;++mode) {
        vertical=mode; book_layout_set_vertical(vertical); hidden=true;
        for(int i=0;i<4;++i) s_blocks[i]=(blk_t){.offset=(size_t)i*2,.len=1,.image=i};
        s_blocks[0].image_width=80; s_blocks[0].image_height=20;
        for(int pass=0;pass<2;++pass) {
            if(pass) assert(apply_reader_option(NULL,1)==APP_REDRAW_PAGE && hidden);
            memset(probes,0,sizeof(probes)); locked_probes=full_reads=0;
            assert(apply_reader_option(NULL,1)==APP_REDRAW_PAGE && !hidden);
            printf("image-dims mode=%s pass=%d calls=%u,%u,%u,%u locked=%u full_svg=%u pages=",mode?"vertical":"horizontal",pass,probes[0],probes[1],probes[2],probes[3],locked_probes,full_reads);
            for(size_t p=0;p<book_layout_page_count();++p) printf(" %zu",book_layout_page_start_offset(p));
            puts(""); fflush(stdout);
            assert(probes[0]==0 && probes[1]==(unsigned)!pass && probes[2]==(unsigned)!pass && probes[3]==1);
            assert(locked_probes==0 && full_reads==(unsigned)!pass);
            static const size_t boundaries[2][4]={{0,4,6},{0,2,4,6}};
            assert(book_layout_page_count()==(mode?4u:3u));
            for(size_t p=0;p<book_layout_page_count();++p)
                assert(book_layout_page_start_offset(p)==boundaries[mode][p]);
            int seen=0;
            for(size_t p=0;p<book_layout_page_count();++p) for(int j=0;j<book_layout_page_image_count(p);++j) {
                int i,w,h; assert(book_layout_page_image_at(p,j,&i,NULL,&w,&h));
                assert(i==seen++ && w==80 && h==20);
            }
            assert(seen==3);
        }
    }
    book_layout_free(); book_epub_close(book);
}
