/* 中文：有界单书侧车，保存失败时保持内存快照。/ English: Bounded per-book sidecar with an unchanged in-memory snapshot on save failure. */
#include "book_annotation_store.h"
#include "book_utf8.h"
#include "memory_manager.h"
#include "psa/crypto.h"
#include "zlib.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef ANNOTATION_SD_ROOT
#define ANNOTATION_SD_ROOT "/sdcard"
#endif
#ifndef ANNOTATION_FLASH_ROOT
#define ANNOTATION_FLASH_ROOT "/flash"
#endif
#define MAX_PAYLOAD (BOOK_ANNOTATION_MAX_FILE - sizeof(book_annotation_file_hdr_t))
#define SIDE_PATH 96

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error MGN1 requires little endian
#endif

static const char *volume(bool internal) {
    return internal ? ANNOTATION_FLASH_ROOT : ANNOTATION_SD_ROOT;
}

static esp_err_t identity(book_annotation_store_t *store, const char *path) {
    if (!path) return ESP_ERR_INVALID_ARG;
    store->internal = strncmp(path, "/flash/", 7) == 0;
    if (!store->internal && strncmp(path, "/sdcard/", 8) != 0) return ESP_ERR_INVALID_ARG;
    size_t length = 0;
    if (psa_crypto_init() != PSA_SUCCESS || psa_hash_compute(PSA_ALG_SHA_256,
        (const uint8_t *)path, strlen(path), store->hash, sizeof(store->hash), &length) != PSA_SUCCESS ||
        length != sizeof(store->hash)) return ESP_FAIL;
    return ESP_OK;
}

static void paths(const book_annotation_store_t *store, char name[SIDE_PATH],
                  char temporary[SIDE_PATH], char backup[SIDE_PATH]) {
    char hex[17];
    for (unsigned i = 0; i < 8; ++i) snprintf(hex + i * 2, 3, "%02x", store->hash[i]);
    const char *root = volume(store->internal);
    snprintf(name, SIDE_PATH, "%s/.readpico/annotations/%s.mgn", root, hex);
    snprintf(temporary, SIDE_PATH, "%s/.readpico/annotations/%s.tmp", root, hex);
    snprintf(backup, SIDE_PATH, "%s/.readpico/annotations/%s.bak", root, hex);
}

static bool mkdir_if_needed(const char *path) {
    struct stat info;
    return mkdir(path, 0775) == 0 || (errno == EEXIST && stat(path, &info) == 0 && S_ISDIR(info.st_mode));
}

static bool remove_if_present(const char *path) {
    return unlink(path) == 0 || errno == ENOENT;
}

static size_t utf8_prefix(const char *text, size_t length, size_t limit) {
    size_t offset = 0;
    while (offset < length && offset < limit) {
        size_t bytes = book_utf8_scalar(text + offset, length - offset, NULL);
        if (!bytes || bytes > limit - offset) break;
        offset += bytes;
    }
    return offset;
}

static bool record_at(const uint8_t *data, size_t remaining, book_annotation_view_t *view) {
    if (remaining < sizeof(view->header)) return false;
    memcpy(&view->header, data, sizeof(view->header));
    const book_annotation_hdr_t *h = &view->header;
    size_t payload = (size_t)h->quote_len + h->note_len;
    if (!h->id || h->byte_start >= h->byte_end || h->style > BOOK_MARK_HIGHLIGHT_GRAY ||
        h->quote_len > BOOK_ANNOTATION_MAX_QUOTE || h->note_len > BOOK_ANNOTATION_MAX_NOTE ||
        h->flags != (h->note_len ? BOOK_ANNOTATION_HAS_NOTE : 0) || payload > remaining - sizeof(*h)) return false;
    view->quote = (const char *)data + sizeof(*h);
    view->note = view->quote + h->quote_len;
    return true;
}

static int order(const book_annotation_hdr_t *a, const book_annotation_hdr_t *b) {
    if (a->chapter != b->chapter) return a->chapter < b->chapter ? -1 : 1;
    if (a->byte_start != b->byte_start) return a->byte_start < b->byte_start ? -1 : 1;
    return (a->id > b->id) - (a->id < b->id);
}

bool book_annotation_store_next(const book_annotation_store_t *store, size_t *cursor, book_annotation_view_t *view) {
    if (!store || !cursor || !view || *cursor >= store->bytes ||
        !record_at(store->data + *cursor, store->bytes - *cursor, view)) return false;
    *cursor += sizeof(view->header) + view->header.quote_len + view->header.note_len;
    return true;
}

static size_t snapshot_capacity(size_t bytes) {
    if (bytes <= 16 * 1024) return 16 * 1024;
    if (bytes <= 32 * 1024) return 32 * 1024;
    return MAX_PAYLOAD;
}

static esp_err_t read_snapshot(book_annotation_store_t *store, const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    book_annotation_file_hdr_t header;
    esp_err_t result = ESP_ERR_INVALID_STATE;
    if (fread(&header, 1, sizeof(header), file) != sizeof(header) || memcmp(header.magic, "MGN1", 4) ||
        header.version != 1 || header.file_size < sizeof(header) || header.file_size > BOOK_ANNOTATION_MAX_FILE ||
        header.count > BOOK_ANNOTATION_MAX_COUNT || memcmp(header.book_path_hash, store->hash, sizeof(store->hash))) goto close;
    size_t length = header.file_size - sizeof(header);
    if (length > store->capacity) {
        if (store->data) mm_free(store->data);
        size_t capacity = snapshot_capacity(length);
        store->data = mm_alloc(MM_OWNER_READER, MM_POOL_PSRAM, capacity, 0, 0);
        store->capacity = store->data ? capacity : 0;
        if (!store->data) { result = ESP_ERR_NO_MEM; goto close; }
    }
    if ((length && fread(store->data, 1, length, file) != length) || fgetc(file) != EOF || ferror(file)) goto close;
    uint32_t expected = header.crc32;
    header.crc32 = 0;
    uLong crc = crc32(0, (const Bytef *)&header, sizeof(header));
    if (length) crc = crc32(crc, store->data, length);
    if (expected != crc) goto close;
    size_t offset = 0;
    book_annotation_hdr_t previous = {0};
    for (uint32_t i = 0; i < header.count; ++i) {
        book_annotation_view_t view;
        if (offset >= length || !record_at(store->data + offset, length - offset, &view) ||
            view.header.id > header.last_id || (i && order(&previous, &view.header) >= 0) ||
            utf8_prefix(view.quote, view.header.quote_len, view.header.quote_len) != view.header.quote_len ||
            utf8_prefix(view.note, view.header.note_len, view.header.note_len) != view.header.note_len) goto close;
        previous = view.header;
        offset += sizeof(view.header) + view.header.quote_len + view.header.note_len;
    }
    if (offset != length) goto close;
    store->count = header.count;
    store->bytes = length;
    store->last_id = header.last_id;
    result = ESP_OK;
close:
    fclose(file);
    return result;
}

void book_annotation_store_close(book_annotation_store_t *store) {
    if (!store) return;
    if (store->data) mm_free(store->data);
    memset(store, 0, sizeof(*store));
}

static esp_err_t read_copies(book_annotation_store_t *store, bool promote) {
    char name[SIDE_PATH], temporary[SIDE_PATH], backup[SIDE_PATH];
    paths(store, name, temporary, backup);
    const char *copies[] = {name, temporary, backup};
    bool damaged = false;
    for (unsigned i = 0; i < 3; ++i) {
        esp_err_t result = read_snapshot(store, copies[i]);
        if (result == ESP_OK) {
            if (i && promote && (!remove_if_present(name) || rename(copies[i], name))) return ESP_FAIL;
            return ESP_OK;
        }
        if (result == ESP_ERR_INVALID_STATE) damaged = true;
        else if (result != ESP_ERR_NOT_FOUND) return result;
    }
    return damaged ? ESP_ERR_INVALID_STATE : ESP_ERR_NOT_FOUND;
}

esp_err_t book_annotation_store_open(book_annotation_store_t *store, const char *path) {
    if (!store) return ESP_ERR_INVALID_ARG;
    book_annotation_store_close(store);
    esp_err_t result = identity(store, path);
    if (result == ESP_OK) result = read_copies(store, true);
    if (result == ESP_OK || result == ESP_ERR_NOT_FOUND) {
        store->opened = true;
        return ESP_OK;
    }
    book_annotation_store_close(store);
    return result;
}

typedef struct { const void *data; size_t size; } fragment_t;

static esp_err_t save(const book_annotation_store_t *store, const fragment_t *parts, size_t n,
                      uint32_t count, uint32_t last_id) {
    char folder[SIDE_PATH];
    const char *root = volume(store->internal);
    snprintf(folder, sizeof(folder), "%s/.readpico", root);
    if (!mkdir_if_needed(folder)) return ESP_FAIL;
    snprintf(folder, sizeof(folder), "%s/.readpico/annotations", root);
    if (!mkdir_if_needed(folder)) return ESP_FAIL;
    char name[SIDE_PATH], temporary[SIDE_PATH], backup[SIDE_PATH];
    paths(store, name, temporary, backup);
    book_annotation_file_hdr_t header = {.magic = {'M', 'G', 'N', '1'}, .version = 1, .file_size = sizeof(header),
                                         .count = count, .last_id = last_id};
    memcpy(header.book_path_hash, store->hash, sizeof(store->hash));
    for (size_t i = 0; i < n; ++i) header.file_size += parts[i].size;
    uLong crc = crc32(0, (const Bytef *)&header, sizeof(header));
    for (size_t i = 0; i < n; ++i) if (parts[i].size) crc = crc32(crc, parts[i].data, parts[i].size);
    header.crc32 = crc;
    FILE *file = fopen(temporary, "wb");
    if (!file) return ESP_FAIL;
    bool written = fwrite(&header, 1, sizeof(header), file) == sizeof(header);
    for (size_t i = 0; i < n && written; ++i) {
        if (parts[i].size) written = fwrite(parts[i].data, 1, parts[i].size, file) == parts[i].size;
    }
    written = written && fflush(file) == 0 && fsync(fileno(file)) == 0;
    if (fclose(file)) written = false;
    if (!written) {
        remove_if_present(temporary);
        return ESP_FAIL;
    }
    // FAT 不保证覆盖式 rename；直到新副本就位前始终保留旧的有效副本。
    // FAT may reject replace-by-rename; keep the old snapshot until the replacement is installed.
    struct stat old;
    bool exists = stat(name, &old) == 0;
    if ((exists && (!remove_if_present(backup) || rename(name, backup))) || (!exists && errno != ENOENT)) {
        remove_if_present(temporary);
        return ESP_FAIL;
    }
    if (rename(temporary, name)) {
        if (exists) rename(backup, name);
        remove_if_present(temporary);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t replace(book_annotation_store_t *store, size_t first, size_t last, const void *record,
                         size_t size, uint32_t count, uint32_t last_id) {
    size_t bytes = store->bytes - (last - first) + size;
    if (bytes > MAX_PAYLOAD) return ESP_ERR_INVALID_SIZE;
    const uint8_t *tail = store->data ? store->data + last : NULL;
    size_t tail_bytes = store->bytes - last;
    fragment_t parts[] = {{store->data, first}, {record, size}, {tail, tail_bytes}};
    size_t capacity = store->capacity;
    uint8_t *grown = NULL;
    if (bytes > capacity) {
        capacity = snapshot_capacity(bytes);
        grown = mm_alloc(MM_OWNER_READER, MM_POOL_PSRAM, capacity, 0, 0);
        if (!grown) return ESP_ERR_NO_MEM;
    }
    esp_err_t result = save(store, parts, 3, count, last_id);
    if (result != ESP_OK) {
        if (grown) mm_free(grown);
        return result;
    }
    if (grown) {
        if (first) memcpy(grown, store->data, first);
        if (tail_bytes) memcpy(grown + first + size, tail, tail_bytes);
        if (store->data) mm_free(store->data);
        store->data = grown;
        store->capacity = capacity;
    } else if (tail_bytes) {
        memmove(store->data + first + size, tail, tail_bytes);
    }
    if (size) memcpy(store->data + first, record, size);
    if (!bytes && store->data) {
        mm_free(store->data);
        store->data = NULL;
        store->capacity = 0;
    }
    store->bytes = bytes;
    store->count = count;
    store->last_id = last_id;
    return ESP_OK;
}

esp_err_t book_annotation_store_put(book_annotation_store_t *store, book_annotation_hdr_t *header,
                                     const char *quote, const char *note) {
    if (!store || !store->opened || !header || header->style > BOOK_MARK_HIGHLIGHT_GRAY) return ESP_ERR_INVALID_ARG;
    book_annotation_hdr_t entry = *header;
    bool insert = entry.id == 0;
    if (insert && (store->count >= BOOK_ANNOTATION_MAX_COUNT || store->last_id == UINT32_MAX)) return ESP_ERR_INVALID_SIZE;
    if (insert) entry.id = store->last_id + 1;
    size_t first = 0, last = 0;
    book_annotation_view_t view;
    while (book_annotation_store_next(store, &last, &view)) {
        if (!insert && view.header.id == entry.id) {
            entry.chapter = view.header.chapter;
            entry.byte_start = view.header.byte_start;
            entry.byte_end = view.header.byte_end;
            entry.created_s = view.header.created_s;
            if (!quote) { quote = view.quote; entry.quote_len = view.header.quote_len; }
            break;
        }
        if (insert && order(&entry, &view.header) < 0) { last = first; break; }
        first = last;
    }
    if (!insert && first == last) return ESP_ERR_NOT_FOUND;
    if (entry.byte_start >= entry.byte_end || (entry.quote_len && !quote) || (entry.note_len && !note))
        return ESP_ERR_INVALID_ARG;
    size_t quote_len = utf8_prefix(quote, entry.quote_len, BOOK_ANNOTATION_MAX_QUOTE);
    size_t note_len = utf8_prefix(note, entry.note_len, BOOK_ANNOTATION_MAX_NOTE);
    if ((entry.quote_len <= BOOK_ANNOTATION_MAX_QUOTE && quote_len != entry.quote_len) ||
        (entry.note_len <= BOOK_ANNOTATION_MAX_NOTE && note_len != entry.note_len)) return ESP_ERR_INVALID_ARG;
    entry.quote_len = quote_len;
    entry.note_len = note_len;
    entry.flags = note_len ? BOOK_ANNOTATION_HAS_NOTE : 0;
    uint8_t record[sizeof(entry) + BOOK_ANNOTATION_MAX_QUOTE + BOOK_ANNOTATION_MAX_NOTE];
    memcpy(record, &entry, sizeof(entry));
    if (quote_len) memcpy(record + sizeof(entry), quote, quote_len);
    if (note_len) memcpy(record + sizeof(entry) + quote_len, note, note_len);
    esp_err_t result = replace(store, first, last, record, sizeof(entry) + quote_len + note_len,
                               store->count + insert, insert ? entry.id : store->last_id);
    if (result == ESP_OK) *header = entry;
    return result;
}

esp_err_t book_annotation_store_remove(book_annotation_store_t *store, uint32_t id) {
    if (!store || !store->opened || !id) return ESP_ERR_INVALID_ARG;
    size_t first = 0, last = 0;
    book_annotation_view_t view;
    while (book_annotation_store_next(store, &last, &view)) {
        if (view.header.id == id) return replace(store, first, last, NULL, 0, store->count - 1, store->last_id);
        first = last;
    }
    return ESP_ERR_NOT_FOUND;
}

/* ---- 路径事务 / Path transactions ---- */

static esp_err_t present(const book_annotation_store_t *store) {
    char name[SIDE_PATH], temp[SIDE_PATH], backup[SIDE_PATH];
    paths(store, name, temp, backup);
    const char *copies[] = {name, temp, backup};
    for (unsigned i = 0; i < 3; ++i) {
        struct stat info;
        if (stat(copies[i], &info) == 0) return ESP_OK;
        if (errno != ENOENT) return ESP_FAIL;
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t book_annotation_store_prepare_move(const char *old_path, const char *new_path) {
    if (!old_path || !new_path) return ESP_ERR_INVALID_ARG;
    if (!strcmp(old_path, new_path)) return ESP_OK;
    book_annotation_store_t to = {0};
    esp_err_t result = identity(&to, new_path);
    if (result != ESP_OK) return result;
    result = present(&to);
    return result == ESP_ERR_NOT_FOUND ? ESP_OK : result == ESP_OK ? ESP_ERR_INVALID_STATE : result;
}

static bool matches(const char *name, const book_annotation_store_t *to, const book_annotation_store_t *from) {
    FILE *file = fopen(name, "rb");
    if (!file) return false;
    book_annotation_file_hdr_t header;
    bool same = fread(&header, 1, sizeof(header), file) == sizeof(header) && !memcmp(header.magic, "MGN1", 4) &&
        header.version == 1 && header.file_size == sizeof(header) + from->bytes && header.count == from->count &&
        header.last_id == from->last_id && !memcmp(header.book_path_hash, to->hash, sizeof(to->hash));
    if (same) {
        uint32_t expected = header.crc32;
        header.crc32 = 0;
        uLong crc = crc32(0, (const Bytef *)&header, sizeof(header));
        if (from->bytes) crc = crc32(crc, from->data, from->bytes);
        same = expected == crc;
    }
    uint8_t buffer[256];
    for (size_t offset = 0; same && offset < from->bytes;) {
        size_t size = from->bytes - offset;
        if (size > sizeof(buffer)) size = sizeof(buffer);
        same = fread(buffer, 1, size, file) == size && !memcmp(buffer, from->data + offset, size);
        offset += size;
    }
    same = same && fgetc(file) == EOF && !ferror(file);
    fclose(file);
    return same;
}

esp_err_t book_annotation_store_relocate(const char *old_path, const char *new_path) {
    if (!old_path || !new_path) return ESP_ERR_INVALID_ARG;
    if (!strcmp(old_path, new_path)) return ESP_OK;
    book_annotation_store_t from = {0}, to = {0};
    esp_err_t result = identity(&from, old_path);
    if (result == ESP_OK) result = identity(&to, new_path);
    if (result == ESP_OK && from.internal == to.internal && !memcmp(from.hash, to.hash, 8)) return ESP_ERR_INVALID_STATE;
    if (result == ESP_OK) result = read_copies(&from, true);
    if (result == ESP_ERR_NOT_FOUND) result = ESP_OK;
    else if (result == ESP_OK) {
        // 写到新散列后才清理源文件；重放只认可完全一致的目标。
        // Remove the source only after persisting the new identity; replay accepts an identical destination.
        result = present(&to);
        if (result == ESP_ERR_NOT_FOUND) {
            fragment_t payload = {from.data, from.bytes};
            result = save(&to, &payload, 1, from.count, from.last_id);
        } else if (result == ESP_OK) {
            char name[SIDE_PATH], temp[SIDE_PATH], backup[SIDE_PATH];
            paths(&to, name, temp, backup);
            if (!matches(name, &to, &from)) {
                struct stat info;
                if (stat(name, &info) == 0 || errno != ENOENT || stat(backup, &info) == 0 || errno != ENOENT) {
                    result = ESP_ERR_INVALID_STATE;
                } else if (matches(temp, &to, &from)) {
                    result = rename(temp, name) == 0 ? ESP_OK : ESP_FAIL;
                } else {
                    fragment_t payload = {from.data, from.bytes};
                    result = save(&to, &payload, 1, from.count, from.last_id);
                }
            }
        }
        if (result == ESP_OK) result = book_annotation_store_forget(old_path);
    }
    book_annotation_store_close(&from);
    return result;
}

esp_err_t book_annotation_store_forget(const char *book_path) {
    book_annotation_store_t store = {0};
    esp_err_t result = identity(&store, book_path);
    if (result != ESP_OK) return result;
    char name[SIDE_PATH], temp[SIDE_PATH], backup[SIDE_PATH];
    paths(&store, name, temp, backup);
    return remove_if_present(backup) && remove_if_present(temp) && remove_if_present(name) ? ESP_OK : ESP_FAIL;
}

/* ---- Markdown 导出 / Markdown export ---- */

static bool markdown(FILE *file, const char *text, size_t length, bool quote) {
    if (quote && fputs("> ", file) < 0) return false;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c == '\r' || c == '\n') {
            if (c == '\r' && i + 1 < length && text[i + 1] == '\n') ++i;
            if (fputs(quote ? "\n> " : " ", file) < 0) return false;
        } else {
            if (c < 0x20 || c == 0x7f) c = ' ';
            if (strchr("\\`*_{}[]<>()#+-.!|~>", c) && fputc('\\', file) == EOF) return false;
            if (fputc(c, file) == EOF) return false;
        }
    }
    return true;
}

static void date_text(uint32_t seconds, char *buffer, size_t capacity, const char *format) {
    time_t value = seconds;
    struct tm calendar;
    if (!seconds || !gmtime_r(&value, &calendar) || !strftime(buffer, capacity, format, &calendar))
        snprintf(buffer, capacity, "—");
}

esp_err_t book_annotation_store_export(const book_annotation_store_t *store, const char *title,
                                        uint32_t now, book_annotation_title_fn chapter_title, void *context) {
    if (!store || !store->opened || !title) return ESP_ERR_INVALID_ARG;
    char folder[SIDE_PATH], label[121];
    snprintf(folder, sizeof(folder), "%s/notes", ANNOTATION_SD_ROOT);
    if (!mkdir_if_needed(folder)) return ESP_FAIL;
    size_t length = utf8_prefix(title, strlen(title), sizeof(label) - 1);
    if (!length) { title = "阅读笔记"; length = strlen(title); }
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)title[i];
        label[i] = c < 0x20 || c == 0x7f || strchr("/\\:*?\"<>|", c) ? '_' : (char)c;
    }
    while (length && (label[length - 1] == '.' || label[length - 1] == ' ')) --length;
    if (!length) label[length++] = '_';
    label[length] = '\0';
    if (label[0] == '.') label[0] = '_';
    // 短散列区分同名书，避免导出时覆盖另一册。/ A short digest keeps same-title books from overwriting each other.
    char name[256], temporary[256], backup[256];
    snprintf(name, sizeof(name), "%s/%s-%02x%02x%02x%02x.md", folder, label,
        store->hash[0], store->hash[1], store->hash[2], store->hash[3]);
    snprintf(temporary, sizeof(temporary), "%s/.notes-%02x%02x%02x%02x.tmp", folder,
        store->hash[0], store->hash[1], store->hash[2], store->hash[3]);
    snprintf(backup, sizeof(backup), "%s/.notes-%02x%02x%02x%02x.bak", folder,
        store->hash[0], store->hash[1], store->hash[2], store->hash[3]);
    FILE *file = fopen(temporary, "wb");
    if (!file) return ESP_FAIL;
    size_t cursor = 0;
    uint32_t notes = 0;
    book_annotation_view_t view;
    while (book_annotation_store_next(store, &cursor, &view)) notes += view.header.note_len != 0;
    char date[24];
    date_text(now, date, sizeof(date), "%Y-%m-%d");
    bool ok = fputs("# 《", file) >= 0 && markdown(file, title, strlen(title), false) &&
        fprintf(file, "》阅读笔记\n> 导出时间：%s · 共 %u 条划线，%u 条笔记\n\n", date,
                (unsigned)store->count, (unsigned)notes) >= 0;
    uint32_t chapter = UINT32_MAX;
    cursor = 0;
    while (ok && book_annotation_store_next(store, &cursor, &view)) {
        if (chapter != view.header.chapter) {
            chapter = view.header.chapter;
            const char *label_text = chapter_title ? chapter_title(context, chapter) : NULL;
            ok = fprintf(file, "## 第%u章", (unsigned)(chapter + 1)) >= 0 &&
                (!label_text || (fputc(' ', file) != EOF && markdown(file, label_text, strlen(label_text), false))) &&
                fputs("\n\n", file) >= 0;
        }
        ok = ok && markdown(file, view.quote, view.header.quote_len, true) && fputs("\n\n", file) >= 0;
        if (ok && view.header.note_len) {
            date_text(view.header.updated_s, date, sizeof(date), "%Y-%m-%d %H:%M UTC");
            ok = fputs("**笔记**：\n", file) >= 0 && markdown(file, view.note, view.header.note_len, true) &&
                fprintf(file, "\n\n（%s）\n\n", date) >= 0;
        }
    }
    ok = ok && fflush(file) == 0 && fsync(fileno(file)) == 0;
    if (fclose(file)) ok = false;
    if (!ok) { remove_if_present(temporary); return ESP_FAIL; }
    struct stat info;
    bool exists = stat(name, &info) == 0;
    if ((exists && (!remove_if_present(backup) || rename(name, backup))) || (!exists && errno != ENOENT)) {
        remove_if_present(temporary);
        return ESP_FAIL;
    }
    if (rename(temporary, name)) {
        if (exists) rename(backup, name);
        remove_if_present(temporary);
        return ESP_FAIL;
    }
    remove_if_present(backup);
    return ESP_OK;
}
