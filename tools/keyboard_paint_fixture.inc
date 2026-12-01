/* SPDX-License-Identifier: Apache-2.0 */
#include "../main/ui/ui_keyboard.c"
#include "ui_note_editor.h"
#include <assert.h>
#include <time.h>
#include "../main/ui/ui_ime_phrases.h"
int html_test_fail_after = -1;
static const char *case_label;
static int note_width = 684, note_height = 1102;
static unsigned note_rows;
static void draw_rect(EpdRect r) {
    if (r.x < 0 || r.y < 0 || r.width <= 0 || r.height <= 0 || r.x + r.width > note_width || r.y + r.height > note_height) {
        fprintf(stderr, "out-of-screen draw (%d,%d %dx%d) on %dx%d\n", r.x, r.y, r.width, r.height, note_width, note_height);
        abort();
    }
}
void ui_fill_round_rect(uint8_t *fb,EpdRect r,int radius,uint8_t gray){(void)fb;(void)radius;(void)gray;draw_rect(r);}
void ui_draw_round_rect(uint8_t *fb,EpdRect r,int radius,uint8_t gray){(void)fb;(void)radius;(void)gray;draw_rect(r);}
void epd_draw_line(int a,int b,int c,int d,uint8_t gray,uint8_t *fb){(void)gray;(void)fb;assert(a>=0&&c>=0&&a<684&&c<684&&b>=0&&d>=0&&b<note_height&&d<note_height);}
void ui_text_fixed_vc(uint8_t *fb,int x,int y,int px,const char *text,enum EpdFontFlags align,bool inverse){(void)fb;(void)align;(void)inverse;assert(x>=0&&x<=684&&y>=0&&y<note_height&&px>0);assert(text);if(x==64&&y==930)case_label=text;if(note_height==1102&&!s_panel&&y>=740&&y<964)assert(!strpbrk(text,"0123456789"));}
int ui_text_fixed_width_px(int px,const char *text){int n=0;for(const unsigned char *p=(const unsigned char *)text;*p;++p)if((*p&192)!=128)n+=*p>=128?px:px/2;return n;}
void ui_text_input_composition(uint8_t *fb,const char *text,EpdRect r,int px){(void)fb;(void)text;(void)px;draw_rect(r);}
bool ui_rect_hit(EpdRect r,uint16_t x,uint16_t y){return x>=r.x&&y>=r.y&&x<r.x+r.width&&y<r.y+r.height;}
void epd_fill_rect(EpdRect r,uint8_t gray,uint8_t *fb){(void)gray;(void)fb;draw_rect(r);}
void ui_clear_rect_fast(uint8_t *fb,EpdRect r){(void)fb;draw_rect(r);}
EpdRect ui_rect_union(EpdRect a,EpdRect b){int x=a.x<b.x?a.x:b.x,y=a.y<b.y?a.y:b.y;int r=a.x+a.width>b.x+b.width?a.x+a.width:b.x+b.width,d=a.y+a.height>b.y+b.height?a.y+a.height:b.y+b.height;return(EpdRect){x,y,r-x,d-y};}
void ui_text_input_draw(uint8_t *fb,const ui_text_edit_t *edit,EpdRect r,int px,bool masked,const char *suffix){(void)fb;(void)edit;(void)px;(void)masked;(void)suffix;draw_rect(r);}
static size_t find(const char *text) {for(size_t i=0;i<s_candidates->count;++i)if(!strcmp(s_candidates->items[i].text,text))return i;assert(!"missing candidate");return 0;}
void ui_fill_rect_fast(EpdRect r,uint8_t gray,uint8_t *fb){epd_fill_rect(r,gray,fb);}
EpdRect ui_inset_rect(EpdRect r,int margin){return (EpdRect){r.x+margin,r.y+margin,r.width-2*margin,r.height-2*margin};}
void ui_draw_button(uint8_t *fb,EpdRect r,const char *label,bool on){(void)fb;(void)label;(void)on;draw_rect(r);}
void ui_text_box(uint8_t *fb,EpdRect r,int px,const char *text,enum EpdFontFlags align,bool inverted){
    (void)fb;(void)px;(void)align;(void)inverted;
    draw_rect(r);
    if (!strcmp(text, "你好")) ++note_rows;
}

