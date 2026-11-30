// SPDX-License-Identifier: Apache-2.0
// 缓存长度按字节存储。/ Exercise exact on-disk byte lengths with the production reader and writer.
#include "book_epub.c"
#include <assert.h>

int main(void) {
    const size_t sizes[] = {0, EPUB_TITLE_CAP - 1, EPUB_TITLE_CAP};
    book_epub_t book = {0};
    char text[EPUB_TITLE_CAP + 1];
    memset(text, 'a', sizeof(text));
    for (size_t i = sizeof(sizes) / sizeof(*sizes); i-- > 0;) {
        text[sizes[i]] = '\0';
        FILE *stream = tmpfile();
        assert(stream && cache_write_text(stream, text));
        rewind(stream);
        const char *result = NULL;
        assert(cache_read_text(&book, stream, &result));
        assert(strcmp(result, text) == 0);
        fclose(stream);
    }
    for (uint16_t length = EPUB_TITLE_CAP; length <= EPUB_TITLE_CAP + 1; ++length) {
        FILE *stream = tmpfile();
        assert(stream && fwrite(&length, sizeof(length), 1, stream) == 1);
        rewind(stream);
        const char *result = NULL;
        assert(!cache_read_text(&book, stream, &result) && !result);
        if (length > EPUB_TITLE_CAP) assert(!feof(stream));
        fclose(stream);
    }
    text_pool_free(&book);
    puts("PASS: EPUB cache strings round-trip at 0, 159 and 160 bytes; truncated and oversized fields rejected");
}
