"""中文：测试生产阅读气泡和听书控件的命中边界。/ English: Exercise production touch geometry for reader bubbles and narration controls."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="mogo-chrome-") as folder:
    out = Path(folder)
    (out / "epdiy.h").write_text('''#pragma once
#include <stdint.h>
typedef struct {int x,y,width,height;} EpdRect;
''')
    (out / "ui_kit.h").write_text('''#pragma once
#include "epdiy.h"
#include <stdbool.h>
#include "assets/ui_icons.h"
#define UI_GRAY_WHITE 255
#define UI_GRAY_BLACK 0
#define EPD_DRAW_ALIGN_CENTER 0
#define EPD_DRAW_ALIGN_LEFT 1
static inline bool ui_rect_hit(EpdRect r,int x,int y){return x>=r.x&&x<r.x+r.width&&y>=r.y&&y<r.y+r.height;}
static inline EpdRect ui_inset_rect(EpdRect r,int x){return (EpdRect){r.x+x,r.y+x,r.width-2*x,r.height-2*x};}
void ui_fill_rect_fast(EpdRect r,int color,uint8_t *fb);
void ui_fill_round_rect(uint8_t *fb,EpdRect r,int rad,int color);
void ui_draw_round_rect(uint8_t *fb,EpdRect r,int rad,int color);
void ui_draw_separator(uint8_t *fb,int y,int x,int w,int color);
void ui_draw_icon(uint8_t *fb,int x,int y,int size,ui_icon_t icon,uint8_t gray);
void ui_text_box(uint8_t *fb,EpdRect r,int px,const char *s,int align,bool invert);
''')
    for filename in ("ui_reader_chrome.c", "ui_tts_bar.c"):
        (out / filename).write_bytes((root / "main/ui" / filename).read_bytes())
    (out / "test.c").write_text(r'''
#include "ui_reader_chrome.h"
#include "ui_tts_bar.h"
#include "ui_kit.h"
#include <assert.h>
#include <stdio.h>
static int width,height,drawn;
static unsigned outline_bookmark, checked_bookmark;
static void bounds(EpdRect r){assert(r.x>=0&&r.y>=0&&r.width>0&&r.height>0&&r.x+r.width<=width&&r.y+r.height<=height);}
void ui_fill_rect_fast(EpdRect r,int color,uint8_t *fb){(void)fb;(void)color;bounds(r);}
void ui_fill_round_rect(uint8_t *fb,EpdRect r,int rad,int color){(void)rad;ui_fill_rect_fast(r,color,fb);}
void ui_draw_round_rect(uint8_t *fb,EpdRect r,int rad,int color){ui_fill_round_rect(fb,r,rad,color);}
void ui_draw_separator(uint8_t *fb,int y,int x,int w,int color){ui_fill_rect_fast((EpdRect){x,y,w,2},color,fb);}
void ui_text_box(uint8_t *fb,EpdRect r,int px,const char *s,int align,bool invert){(void)fb;(void)px;(void)s;(void)align;(void)invert;bounds(r);++drawn;}
void ui_draw_icon(uint8_t *fb,int x,int y,int size,ui_icon_t icon,uint8_t gray){
    assert(icon < UI_ICON_COUNT);
    outline_bookmark += icon == UI_ICON_BOOKMARK;
    checked_bookmark += icon == UI_ICON_BOOKMARK_CHECK;
    ui_fill_rect_fast((EpdRect){x-size/2,y-size/2,size,size},gray,fb);
}
static void orientation(int w,int h){
    width=w;height=h;uint8_t fb=0;
    outline_bookmark = checked_bookmark = 0;
    ui_reader_chrome_draw(&fb, READER_CHROME_TOP, w, h, (EpdRect){0}, "title", "", false);
    assert(outline_bookmark == 1 && checked_bookmark == 0);
    for(int y=0;y<=h;y+=h/2)for(int x=0;x<=w;x+=w/2){
        EpdRect anchor={x,y,3,25};
        for(int kind=READER_CHROME_TOP;kind<=READER_CHROME_NOTE;++kind){
            EpdRect area=ui_reader_chrome_bounds(kind,w,h,anchor);bounds(area);
            ui_reader_chrome_draw(&fb,kind,w,h,anchor,"title","note",true);
            unsigned seen=0;
            for(int yy=area.y;yy<area.y+area.height;yy+=4)
                for(int xx=area.x;xx<area.x+area.width;xx+=4){
                    int hit=ui_reader_chrome_hit(kind,w,h,anchor,xx,yy);
                    assert(hit<5);if(hit>=0)seen|=1u<<hit;
                }
            assert(seen==(kind==READER_CHROME_NOTE?3u:(kind==READER_CHROME_STYLES||kind==READER_CHROME_ACTIONS)?31u:15u));
            assert(ui_reader_chrome_hit(kind,w,h,anchor,w,h)<0);
        }
    }
    assert(outline_bookmark == 1 && checked_bookmark > 0);
    EpdRect upper = {w / 2, 2, 38, 24}, lower = {w / 2, h - 30, 38, 24};
    EpdRect top_tip = ui_reader_chrome_bounds(READER_CHROME_ACTIONS, w, h, upper);
    EpdRect bottom_tip = ui_reader_chrome_bounds(READER_CHROME_ACTIONS, w, h, lower);
    assert(ui_reader_chrome_hit(READER_CHROME_ACTIONS, w, h, upper, w / 2, top_tip.y + 2) < 0);
    assert(ui_reader_chrome_hit(READER_CHROME_ACTIONS, w, h, lower, w / 2, bottom_tip.y + bottom_tip.height - 3) < 0);
    const char *labels[UI_TTS_COUNT]={"play","prev","next","speed","voice","timer","route","pair","close"};
    drawn=0;ui_tts_bar_draw(&fb,w,h,"status",labels);assert(drawn==UI_TTS_COUNT+1);
    for(int i=0;i<UI_TTS_COUNT;++i){
        EpdRect r=ui_tts_bar_cell(w,h,i);bounds(r);
        for(int xx=r.x;xx<r.x+r.width;++xx){
            assert(ui_tts_bar_hit(w,h,xx,r.y)==i);
            assert(ui_tts_bar_hit(w,h,xx,r.y+r.height-1)==i);
            assert(ui_tts_bar_hit(w,h,xx,r.y+r.height)<0);
        }
    }
}
int main(void){orientation(684,1216);orientation(1216,684);puts("reader_chrome: PASS (portrait and landscape paint bounds, hit zones and separators)");}
''')
    exe = out / "overlay"
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
        "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-g", "-Imain", "-Imain/ui", f"-I{out}",
        str(out / "test.c"), str(out / "ui_reader_chrome.c"), str(out / "ui_tts_bar.c"), "-o", str(exe),
    ], cwd=root, check=True)
    subprocess.run([str(exe)], check=True)
