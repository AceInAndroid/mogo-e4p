// 中文：真实 PRG1 文件的有界回读、分配峰值和发布故障回归。
// English: Real PRG1 bounded readback, peak allocation and publication fault regressions.
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef PROGRESS_TEST_COPIES
#define PROGRESS_TEST_COPIES 1
#endif

static struct { void *ptr; size_t size; } allocations[4];
static size_t live_bytes, peak_bytes, largest_read, read_bytes;
static unsigned read_calls, eof_calls, whole_payload_reads, sync_calls, close_calls, rename_calls;
static FILE *temporary_write, *temporary_read;
static bool saw_eof;
static char temporary_path[256];
static enum {
    NONE, MAGIC, SEAL, CONTENT, RESEALED_CONTENT, SHORT_HEADER, SHORT_PAYLOAD,
    TRAILING, OPEN_READ, READ_HEADER, READ_PAYLOAD, READ_EOF, CLOSE_READ,
    WRITE_HEADER, WRITE_PAYLOAD, FLUSH_WRITE, SYNC_WRITE, CLOSE_WRITE,
    RENAME_BACKUP, RENAME_PUBLISH, UNLINK_BACKUP, UNLINK_FINAL, RENAME_RECOVERY, UNLINK_CLEANUP
} fault;

static size_t allocation_slot(void *ptr) {
    for (size_t i = 0; i < 4; ++i) if (allocations[i].ptr == ptr) return i;
    assert(false);
    return 0;
}
static void account(size_t i, void *ptr, size_t size) {
    live_bytes -= allocations[i].size;
    allocations[i].ptr = ptr;
    allocations[i].size = size;
    live_bytes += size;
    if (live_bytes > peak_bytes) peak_bytes = live_bytes;
}
static void *tracked_malloc(size_t size) {
    void *ptr = malloc(size);
    if (ptr) account(allocation_slot(NULL), ptr, size);
    return ptr;
}
static void *tracked_realloc(void *ptr, size_t size) {
    size_t i = allocation_slot(ptr);
    void *next = realloc(ptr, size);
    if (next) account(i, next, size);
    return next;
}
static void tracked_free(void *ptr) {
    if (ptr) account(allocation_slot(ptr), NULL, 0);
    free(ptr);
}
static bool extension(const char *path, const char *ext) {
    size_t n = strlen(path), k = strlen(ext);
    return n >= k && !strcmp(path + n - k, ext);
}
static FILE *tracked_fopen(const char *path, const char *mode) {
    bool tmp = extension(path, ".tmp");
    if (tmp && !strcmp(mode, "rb") && fault == OPEN_READ) { errno = EIO; return NULL; }
    FILE *f = fopen(path, mode);
    if (f && tmp) {
        if (!strcmp(mode, "wb")) {
            temporary_write = f;
            assert(strlen(path) < sizeof(temporary_path));
            strcpy(temporary_path, path);
        } else if (!strcmp(mode, "rb")) temporary_read = f;
    }
    return f;
}
static size_t tracked_fread(void *ptr, size_t size, size_t count, FILE *f) {
    if (size == 1 && count > 1024 && ftell(f) == 8) ++whole_payload_reads;
    if (f == temporary_read) {
        size_t bytes = size * count;
        if (bytes > largest_read) largest_read = bytes;
        ++read_calls;
        if ((fault == READ_HEADER && ftell(f) == 0) ||
            (fault == READ_PAYLOAD && ftell(f) == 8)) return 0;
        size_t n = fread(ptr, size, count, f);
        read_bytes += n * size;
        return n;
    }
    return fread(ptr, size, count, f);
}
int tracked_fgetc(FILE *f) {
    int c = fgetc(f);
    if (f == temporary_read) {
        ++eof_calls;
        if (c == EOF) saw_eof = true;
    }
    return c;
}
static int tracked_ferror(FILE *f) {
    return ferror(f) || (f == temporary_read &&
        (fault == READ_HEADER || fault == READ_PAYLOAD || fault == READ_EOF));
}
static size_t tracked_fwrite(const void *ptr, size_t size, size_t count, FILE *f) {
    if (f == temporary_write && ((fault == WRITE_HEADER && ftell(f) == 0) ||
        (fault == WRITE_PAYLOAD && ftell(f) == 8))) return 0;
    return fwrite(ptr, size, count, f);
}
static int tracked_fflush(FILE *f) {
    if (f == temporary_write && fault == FLUSH_WRITE) { errno = EIO; return EOF; }
    return fflush(f);
}
static int tracked_fsync(int fd) {
    ++sync_calls;
    assert(temporary_write && fd == fileno(temporary_write));
    if (fault == SYNC_WRITE) { errno = EIO; return -1; }
    return fsync(fd);
}
static void damage_temporary(void) {
    if (fault < MAGIC || fault > TRAILING) return;
    FILE *f = fopen(temporary_path, "r+b");
    assert(f && !fseek(f, 0, SEEK_END));
    long end = ftell(f);
    assert(end > 8);
    if (fault == SHORT_HEADER || fault == SHORT_PAYLOAD) {
        assert(!ftruncate(fileno(f), fault == SHORT_HEADER ? 7 : end - 1));
    } else if (fault == TRAILING) {
        assert(fputc('x', f) != EOF);
    } else {
        long offset = fault == MAGIC ? 0 : fault == SEAL ? 4 : end - 1;
        assert(!fseek(f, offset, SEEK_SET));
        int c = fgetc(f);
        assert(c != EOF && !fseek(f, offset, SEEK_SET) && fputc(c ^ 1, f) != EOF);
        if (fault == RESEALED_CONTENT) {
            // 修改合法记录字段并重封校验；仅比较校验和仍不足以通过。
            // Change a valid record field and reseal it; checking only the checksum is insufficient.
            assert(!fseek(f, offset, SEEK_SET) && fputc(c, f) != EOF);
            assert(!fseek(f, 8 + 8, SEEK_SET));
            c = fgetc(f);
            assert(c != EOF && !fseek(f, 8 + 8, SEEK_SET) && fputc(c ^ 1, f) != EOF);
            assert(!fseek(f, 8, SEEK_SET));
            uint32_t h = UINT32_C(2166136261);
            while ((c = fgetc(f)) != EOF) h = (h ^ (uint8_t)c) * UINT32_C(16777619);
            uint8_t seal[4] = { h, h >> 8, h >> 16, h >> 24 };
            assert(!ferror(f) && !fseek(f, 4, SEEK_SET) && fwrite(seal, 1, 4, f) == 4);
        }
    }
    assert(!fclose(f));
}
static int tracked_fclose(FILE *f) {
    bool writing = f == temporary_write, reading = f == temporary_read;
    int result = fclose(f);
    if (writing) {
        temporary_write = NULL;
        ++close_calls;
        if (!result) damage_temporary();
        if (fault == CLOSE_WRITE) result = EOF;
    }
    if (reading) {
        temporary_read = NULL;
        if (fault == CLOSE_READ) result = EOF;
    }
    return result;
}
static int tracked_rename(const char *from, const char *to) {
    ++rename_calls;
    if ((fault == RENAME_BACKUP && extension(to, ".bak")) ||
        (fault == RENAME_PUBLISH && extension(from, ".tmp")) ||
        (fault == RENAME_RECOVERY && extension(from, ".bak"))) { errno = EIO; return -1; }
    if (extension(from, ".tmp") || extension(to, ".bak")) {
        if (PROGRESS_TEST_COPIES == 1) assert(saw_eof);
        assert(sync_calls == 1 && close_calls == 1 && !temporary_write && !temporary_read);
    }
    return rename(from, to);
}
static int tracked_unlink(const char *path) {
    if ((fault == UNLINK_BACKUP && extension(path, ".bak")) ||
        (fault == UNLINK_FINAL && extension(path, ".dat")) ||
        (fault == UNLINK_CLEANUP && rename_calls == 2 && extension(path, ".bak"))) { errno = EIO; return -1; }
    return unlink(path);
}
#define malloc tracked_malloc
#define realloc tracked_realloc
#define free tracked_free
#define fopen tracked_fopen
#define fread tracked_fread
#define fgetc tracked_fgetc
#define ferror tracked_ferror
#define fwrite tracked_fwrite
#define fflush tracked_fflush
#define fsync tracked_fsync
#define fclose tracked_fclose
#define rename tracked_rename
#define unlink tracked_unlink
#ifndef PROGRESS_TEST_SOURCE
#define PROGRESS_TEST_SOURCE "../main/book/book_progress_store.c"
#endif
#include PROGRESS_TEST_SOURCE
#undef malloc
#undef realloc
#undef free
#undef fopen
#undef fread
#undef fgetc
#undef ferror
#undef fwrite
#undef fflush
#undef fsync
#undef fclose
#undef rename
#undef unlink

static void reset_metrics(void) {
    assert(!live_bytes && !temporary_write && !temporary_read);
    peak_bytes = largest_read = read_bytes = 0;
    read_calls = eof_calls = whole_payload_reads = sync_calls = close_calls = rename_calls = 0;
    saw_eof = false;
}
static size_t make_row(uint8_t row[PROGRESS_CAP], const char *path, unsigned value) {
    size_t n = strlen(path) + 1;
    assert(PROGRESS_HEADER + n <= PROGRESS_CAP);
    memset(row, 0, PROGRESS_CAP);
    memcpy(row, "RPB\2", 4);
    row[8] = value;
    row[22] = n; row[23] = n >> 8;
    memcpy(row + PROGRESS_HEADER, path, n);
    return PROGRESS_HEADER + n;
}
static void expect_row(const char *path, const uint8_t *expected, size_t len) {
    uint8_t row[PROGRESS_CAP];
    size_t n = 0;
    assert(progress_store_get(path, row, &n) == (expected ? ESP_OK : ESP_ERR_NOT_FOUND));
    if (expected) assert(n == len && !memcmp(row, expected, len));
    assert(!live_bytes);
}
static void bucket_names(const char *path, char dat[80], char bak[80], char tmp[80]) {
    snprintf(dat, 80, "progress/%02x.dat", bucket(path));
    snprintf(bak, 80, "progress/%02x.bak", bucket(path));
    snprintf(tmp, 80, "progress/%02x.tmp", bucket(path));
}
static void check_disk(const char *path, const uint8_t *payload, size_t len) {
    FILE *f = fopen(path, "rb");
    uint8_t head[8], chunk[1024];
    uint32_t h = digest(payload, len);
    uint8_t expected[8] = { 'P', 'R', 'G', '1', h, h >> 8, h >> 16, h >> 24 };
    assert(f && fread(head, 1, 8, f) == 8 && !memcmp(head, expected, 8));
    for (size_t offset = 0; offset < len;) {
        size_t n = len - offset < sizeof(chunk) ? len - offset : sizeof(chunk);
        assert(fread(chunk, 1, n, f) == n && !memcmp(chunk, payload + offset, n));
        offset += n;
    }
    assert(fgetc(f) == EOF && !ferror(f) && !fclose(f));
}
static void clear_store(void) {
    fault = NONE;
    assert(clean(LIVE) == ESP_OK);
    reset_metrics();
}
static void check_failures(void) {
    const char *path = "/sdcard/recovery.epub";
    uint8_t old[PROGRESS_CAP], next[PROGRESS_CAP];
    size_t len = make_row(old, path, 1);
    make_row(next, path, 2);
    char dat[80], bak[80], tmp[80];
    bucket_names(path, dat, bak, tmp);
    for (int mode = MAGIC; mode <= UNLINK_FINAL; ++mode) {
        reset_metrics();
        assert(progress_store_put(path, old, len) == ESP_OK);
        reset_metrics();
        fault = mode;
        bool deleting = mode == UNLINK_FINAL;
        esp_err_t e = progress_store_put(path, deleting ? NULL : next, deleting ? 0 : len);
        assert(e == (mode <= TRAILING ? ESP_ERR_INVALID_STATE : ESP_FAIL));
        assert(!live_bytes && !temporary_read && !temporary_write);
        if (mode <= CLOSE_READ) assert(!rename_calls);
        if (mode == RENAME_PUBLISH) {
            assert(access(dat, F_OK) != 0 && !access(bak, F_OK));
            check_disk(bak, old, len);
        } else check_disk(dat, old, len);
        fault = NONE;
        // 每次查询重新打开文件；只读恢复不得改动备份或残留临时文件。
        // Each query reopens files; read-only recovery must preserve backups and stale temporary files.
        expect_row(path, old, len);
        if (mode == RENAME_PUBLISH) {
            assert(access(dat, F_OK) != 0 && !access(bak, F_OK) && !access(tmp, F_OK));
            reset_metrics();
            fault = RENAME_RECOVERY;
            assert(progress_store_put(path, next, len) == ESP_FAIL);
            fault = NONE;
            expect_row(path, old, len);
            assert(access(dat, F_OK) != 0 && !access(bak, F_OK));
        }
        reset_metrics();
        assert(progress_store_put(path, next, len) == ESP_OK);
        expect_row(path, next, len);
        check_disk(dat, next, len);
        assert(access(bak, F_OK) != 0 && access(tmp, F_OK) != 0);
        assert(progress_store_put(path, NULL, 0) == ESP_OK);
        expect_row(path, NULL, 0);
    }
    clear_store();
    fault = RENAME_PUBLISH;
    assert(progress_store_put(path, next, len) == ESP_FAIL);
    fault = NONE;
    expect_row(path, NULL, 0);
    assert(access(dat, F_OK) != 0 && access(bak, F_OK) != 0 && !access(tmp, F_OK));
    reset_metrics();
    assert(progress_store_put(path, old, len) == ESP_OK);
    reset_metrics();
    fault = UNLINK_CLEANUP;
    assert(progress_store_put(path, next, len) == ESP_OK);
    fault = NONE;
    expect_row(path, next, len);
    check_disk(bak, old, len);
    reset_metrics();
    assert(progress_store_put(path, old, len) == ESP_OK && access(bak, F_OK) != 0);
    clear_store();
    puts("progress storage: corrupt/short/trailing readback, I/O and replacement failures, reopen recovery passed");
}

static void check_peak(void) {
    // 构造同桶长路径，直接写入兼容 PRG1 基线，避免建库本身污染测量。
    // Seed a compatible PRG1 bucket of long same-bucket paths without measuring fixture setup.
    uint8_t *payload = malloc(BUCKET_LIMIT);
    assert(payload);
    char path[BOOK_STORE_PATH_MAX], target[BOOK_STORE_PATH_MAX], added[BOOK_STORE_PATH_MAX] = { 0 };
    uint8_t row[PROGRESS_CAP], next[PROGRESS_CAP];
    size_t total = 0, len = 0;
    unsigned count = 0;
    for (unsigned i = 0;; ++i) {
        assert(i < 1000000);
        memset(path, 'a', sizeof(path));
        int n = snprintf(path, sizeof(path), "/sdcard/books/%08u/", i);
        assert(n > 0);
        memset(path + n, 'a', sizeof(path) - (size_t)n - 6);
        memcpy(path + sizeof(path) - 6, ".epub", 6);
        if (bucket(path) != 0) continue;
        len = make_row(row, path, count);
        if (total + len > BUCKET_LIMIT - PROGRESS_CAP) { strcpy(added, path); break; }
        memcpy(payload + total, row, len);
        total += len;
        strcpy(target, path);
        ++count;
    }
    char dat[80], bak[80], tmp[80];
    bucket_names(target, dat, bak, tmp);
    assert(!mkdir(LIVE, 0700));
    FILE *f = fopen(dat, "wb");
    uint32_t h = digest(payload, total);
    uint8_t head[8] = { 'P', 'R', 'G', '1', h, h >> 8, h >> 16, h >> 24 };
    assert(f && fwrite(head, 1, 8, f) == 8 && fwrite(payload, 1, total, f) == total && !fclose(f));
    assert(total > BUCKET_LIMIT - 2 * PROGRESS_CAP);
    for (unsigned operation = 0; operation < 3; ++operation) {
        const char *owner = operation == 1 ? added : target;
        len = make_row(next, owner, 240 + operation);
        size_t expected_size = operation == 1 ? total + len : total;
        reset_metrics();
        assert(progress_store_put(owner, operation == 2 ? NULL : next, operation == 2 ? 0 : len) == ESP_OK);
        size_t resident = operation == 2 ? total + len : expected_size;
        size_t expected_peak = resident + (PROGRESS_TEST_COPIES - 1) * expected_size;
        assert(peak_bytes == expected_peak && !live_bytes);
        assert(read_bytes == expected_size + 8 && whole_payload_reads == PROGRESS_TEST_COPIES);
        if (PROGRESS_TEST_COPIES == 1) {
            assert(largest_read <= 1024 && saw_eof && eof_calls == 1);
            assert(read_calls == 1 + (expected_size + 1023) / 1024);
        } else {
            assert(read_calls == 2 && eof_calls == 0);
        }
        printf("progress storage near128KiB %s: payload=%zu peak_live_heap=%zu max_verify_read=%zu "
               "whole_payload_reads=%u verify_fread_calls=%u verify_eof_calls=%u verify_bytes=%zu\n",
               operation == 0 ? "update" : operation == 1 ? "add" : "delete", expected_size, peak_bytes,
               largest_read, whole_payload_reads, read_calls, eof_calls, read_bytes);
        if (operation == 0) memcpy(payload + total - len, next, len);
        if (operation == 1) memcpy(payload + total, next, len);
        if (operation == 2) memmove(payload + total - len, payload + total, len);
        check_disk(dat, payload, expected_size);
        expect_row(owner, operation == 2 ? NULL : next, len);
    }
    const int corruptions[] = { MAGIC, CONTENT, RESEALED_CONTENT, SHORT_PAYLOAD, TRAILING };
    len = make_row(next, added, 250);
    for (size_t i = 0; i < sizeof(corruptions) / sizeof(corruptions[0]); ++i) {
        reset_metrics();
        fault = corruptions[i];
        assert(progress_store_put(added, next, len) == ESP_ERR_INVALID_STATE);
        assert(!live_bytes && !rename_calls);
        if (PROGRESS_TEST_COPIES == 1) assert(largest_read <= 1024);
        fault = NONE;
        check_disk(dat, payload, total);
        expect_row(added, payload + total - len, len);
    }
    free(payload);
    clear_store();
}
static void check_final_row(void) {
    const char *path = "/sdcard/final.epub";
    uint8_t row[PROGRESS_CAP];
    size_t len = make_row(row, path, 1);
    reset_metrics();
    assert(progress_store_put(path, row, len) == ESP_OK);
    reset_metrics();
    assert(progress_store_put(path, row, len) == ESP_OK && !sync_calls && !read_calls);
    reset_metrics();
    assert(progress_store_put(path, NULL, 0) == ESP_OK && !sync_calls && !read_calls);
    expect_row(path, NULL, 0);
    char dat[80], bak[80], tmp[80];
    bucket_names(path, dat, bak, tmp);
    assert(access(dat, F_OK) != 0 && access(bak, F_OK) != 0 && access(tmp, F_OK) != 0);
    clear_store();
    puts("progress storage: unchanged row and final-row deletion passed");
}
int main(void) {
    char work[] = "/tmp/mogo-progress-store-XXXXXX";
    char cwd[4096];
    assert(getcwd(cwd, sizeof(cwd)) && mkdtemp(work) && !chdir(work));
    check_failures();
    check_peak();
    check_final_row();
    assert(!chdir(cwd) && !rmdir(work));
    puts("progress storage: all checks passed");
    return 0;
}
