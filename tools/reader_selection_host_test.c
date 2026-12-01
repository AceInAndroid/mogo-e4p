/* SPDX-License-Identifier: LicenseRef-Kiikoread-Personal-Study-1.0
 * 中文：真实 UTF-8 选区的正反向、跨行、上限与字格命中测试。
 * English: Actual UTF-8 selection tests for reverse/cross-line ranges, limits and cell hits. */
#include "reader_selection.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void) {
    const char *text="踽踽独行\n𠮷\xEF\xB8\x80";
    book_layout_glyph_t g[]={{0,3,10,10,20,20},{3,3,30,10,20,20},{6,3,10,40,20,20},{9,3,30,40,20,20},
        {13,4,10,70,20,20},{17,3,30,70,1,20}};
    reader_selection_t s={0};
    assert(!reader_selection_begin(&s,text,strlen(text),g,6,0,1,2,2));
    assert(reader_selection_begin(&s,text,strlen(text),g,6,0,1,15,15));assert(!strcmp(s.query,"踽"));
    assert(reader_selection_move(&s,text,strlen(text),g,6,45,45));assert(!strcmp(s.query,"踽踽独行"));
    reader_selection_cancel(&s);assert(!s.active);
    assert(reader_selection_begin(&s,text,strlen(text),g,6,0,1,45,45));
    assert(reader_selection_move(&s,text,strlen(text),g,6,15,15));assert(!strcmp(s.query,"踽踽独行"));
    assert(reader_selection_begin(&s,text,strlen(text),g,6,0,1,15,75));assert(!strcmp(s.query,"𠮷\xEF\xB8\x80"));
    assert(reader_selection_begin(&s,text,strlen(text),g,6,0,1,30,75));assert(!strcmp(s.query,"𠮷\xEF\xB8\x80"));
    assert(reader_selection_utf8("\xf4\x8f\xbf\xbf",4)==1);
    char one[READER_SELECTION_BYTES+1];
    size_t next=reader_selection_character("𠮷\xEF\xB8\x80踽",0,one);
    assert(next==7&&!strcmp(one,"𠮷\xEF\xB8\x80"));
    assert(reader_selection_character("𠮷\xEF\xB8\x80踽",next,one)==10&&!strcmp(one,"踽"));
    assert(reader_selection_character("　\n踽",0,one)==7&&!strcmp(one,"踽"));
    const char *invalid[]={"\xc0\xaf","\xed\xa0\x80","\xf4\x90\x80\x80","\xe4\xb8"};
    for(unsigned i=0;i<4;++i)assert(!reader_selection_utf8(invalid[i],strlen(invalid[i])));
    char many[READER_SELECTION_BYTES + 2];
    book_layout_glyph_t cells[READER_SELECTION_BYTES + 1];
    memset(many, 'a', sizeof(many) - 1);
    many[sizeof(many) - 1] = 0;
    for (unsigned i = 0; i <= READER_SELECTION_BYTES; ++i)
        cells[i] = (book_layout_glyph_t){i, 1, i % 32 * 5, i / 32 * 10, 5, 10};
    assert(reader_selection_begin(&s, many, sizeof(cells)/sizeof(*cells), cells, READER_SELECTION_BYTES + 1, 1, 2, 1, 1));
    assert(reader_selection_move(&s, many, READER_SELECTION_BYTES + 1, cells, READER_SELECTION_BYTES + 1, 156, 151));
    assert(strlen(s.query) == READER_SELECTION_BYTES);
    assert(!reader_selection_move(&s, many, READER_SELECTION_BYTES + 1, cells, READER_SELECTION_BYTES + 1, 1, 161));
    assert(strlen(s.query) == READER_SELECTION_BYTES);
    assert(!reader_selection_english_key(s.query, one));
    many[33] = 0;
    assert(!reader_selection_english_key(many, one));
    many[32] = 0;
    assert(reader_selection_english_key(many, one) && strlen(one) == 32);
    memset(many, ' ', 129);
    memcpy(many + 124, "word", 4);
    many[128] = 0;
    assert(reader_selection_english_key(many, one) && !strcmp(one, "word"));
    many[128] = ' ';
    many[129] = 0;
    assert(!reader_selection_english_key(many, one));
    const char *phrase="中take off, don’t well‑being中";
    book_layout_glyph_t latin[40]; size_t count=0;
    for(size_t at=0;at<strlen(phrase);) {
        size_t n=(unsigned char)phrase[at]<128?1:3;
        latin[count]=(book_layout_glyph_t){at,n,count*10,10,10,10};
        at+=n; ++count;
    }
    assert(reader_selection_begin(&s,phrase,strlen(phrase),latin,count,3,2,32,12));
    assert(!strcmp(s.query,"take")&&!reader_selection_move(&s,phrase,strlen(phrase),latin,count,32,12));
    assert(reader_selection_move(&s,phrase,strlen(phrase),latin,count,82,12)&&!strcmp(s.query,"take off"));
    assert(reader_selection_begin(&s,phrase,strlen(phrase),latin,count,3,2,72,12)&&!strcmp(s.query,"off"));
    assert(reader_selection_move(&s,phrase,strlen(phrase),latin,count,12,12)&&!strcmp(s.query,"take off"));
    assert(reader_selection_begin(&s,phrase,strlen(phrase),latin,count,3,2,112,12)&&!strcmp(s.query,"don’t"));
    s.extend_word=false;
    assert(reader_selection_move(&s,phrase,strlen(phrase),latin,count,132,12)&&!strcmp(s.query,"don"));
    assert(reader_selection_begin(&s,phrase,strlen(phrase),latin,count,3,2,182,12)&&!strcmp(s.query,"well‑being"));
    // 选区只能扩到本页字格，不能从章节原文扩入邻页。/ Expand only over visible cells, not chapter bytes outside the page.
    assert(reader_selection_begin(&s,phrase,strlen(phrase),latin+2,3,4,2,32,12)&&!strcmp(s.query,"ake"));
    assert(reader_selection_english_key("《  Don’t! 》",one)&&!strcmp(one,"don't"));
    assert(reader_selection_english_key("Ｔ Take 　\nOFF！",one)==false);
    assert(reader_selection_english_key(" Take 　\nOFF！",one)&&!strcmp(one,"take off"));
    assert(reader_selection_english_key("Élan well‑being",one)&&!strcmp(one,"élan well-being"));
    assert(!reader_selection_english_key("take…off",one));
    assert(!reader_selection_english_key("中hello",one));
    assert(!reader_selection_english_key("123",one));
    puts("PASS: actual UTF-8 selection, exact/reverse/cross-line ranges, extension codepoint, variation cluster and bounded rejection");
}
