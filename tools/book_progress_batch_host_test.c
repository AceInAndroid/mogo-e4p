// 中文：真实桶和目录扫描的批量进度回归；仅替换平台接口、分配失败和 I/O 计数。
// English: Batch-progress regression with real buckets and directory scans; replace only platform APIs, allocation failure and I/O counters.
#define main book_storage_regression
#define nvs_open storage_nvs_open
#include "book_storage_host_test.c"
#undef nvs_open
#undef main
esp_err_t nvs_open(const char *ns, int mode, nvs_handle_t *handle);
#include <dirent.h>
#include <errno.h>

static unsigned payload_reads[32], read_opens[32];
static FILE *read_stream;
static unsigned read_bucket;
static void *live_payload;
static bool fail_group, single_bucket;
static FILE *counted_fopen(const char *path, const char *mode) {
    FILE *f = fopen(path, mode);
    if (f && !strcmp(mode, "rb")) {
        const char *base = strrchr(path, '/');
        assert(base && sscanf(base + 1, "%2x", &read_bucket) == 1 && read_bucket < 32);
        read_stream = f;
        ++read_opens[read_bucket];
    }
    return f;
}
static size_t counted_fread(void *ptr, size_t size, size_t count, FILE *f) {
    bool payload = f == read_stream && ftell(f) == 8 && size == 1 && count;
    size_t n = fread(ptr, size, count, f);
    if (payload && n == count) {
        if (single_bucket) { assert(!live_payload); live_payload = ptr; }
        ++payload_reads[read_bucket];
    }
    return n;
}
static void *group_malloc(size_t bytes) {
    if (fail_group) { fail_group = false; return NULL; }
    return malloc(bytes);
}
static void counted_free(void *ptr) {
    if (ptr == live_payload) live_payload = NULL;
    free(ptr);
}
#define fopen counted_fopen
#define fread counted_fread
#define malloc group_malloc
#define free counted_free
#include "../main/book/book_progress_store.c"
#undef fopen
#undef fread
#undef malloc
#undef free

static int open_dirs, loss_after = -1, files_read;
static DIR *tracked_opendir(const char *path) {
    DIR *dir = opendir(path);
    if (dir) ++open_dirs;
    return dir;
}
static struct dirent *tracked_readdir(DIR *dir) {
    if (loss_after >= 0 && files_read >= loss_after) { errno = EIO; return NULL; }
    struct dirent *ent = readdir(dir);
    if (ent && ent->d_name[0] != '.') ++files_read;
    return ent;
}
static int tracked_closedir(DIR *dir) {
    assert(open_dirs > 0);
    --open_dirs;
    return closedir(dir);
}
static unsigned path_comparisons, fail_index_allocation;
static bool fail_catalog_grow;
static int counted_strcmp(const char *a, const char *b) {
    ++path_comparisons;
    return strcmp(a, b);
}
#define strcmp counted_strcmp
#define opendir tracked_opendir
#define readdir tracked_readdir
#define closedir tracked_closedir
#include "../main/book/book_shelf_scan.c"
#undef strcmp
#undef opendir
#undef readdir
#undef closedir

int nvs_open(const char *ns, int mode, nvs_handle_t *handle) {
    if (strcmp(ns, "rp_books")) { *handle = 0; return ESP_ERR_NVS_NOT_FOUND; }
    return storage_nvs_open(ns, mode, handle);
}
const char *app_settings_books_dir(void) { return "/sdcard/books"; }
void *heap_caps_calloc(size_t n, size_t size, int caps) {
    (void)caps;
    if (fail_index_allocation && --fail_index_allocation == 0) return NULL;
    return calloc(n, size);
}
void *heap_caps_realloc(void *ptr, size_t size, int caps) {
    (void)caps;
    return fail_catalog_grow ? NULL : realloc(ptr, size);
}
bool pico_boot_asset_allowed(const char *path) { (void)path; return true; }
bool book_metadata_supported(const char *path) { (void)path; return false; }
esp_err_t book_metadata_cached(const char *path, char *title, size_t tc, char *author, size_t ac) {
    (void)path; (void)title; (void)tc; (void)author; (void)ac; return ESP_ERR_NOT_FOUND;
}
esp_err_t book_metadata_read(const char *path, char *title, size_t tc, char *author, size_t ac) {
    return book_metadata_cached(path, title, tc, author, ac);
}
bool book_title_from_path(const char *path, char *out, size_t cap) {
    (void)path; (void)out; (void)cap; return false;
}
bool book_search_match(const char *name, const char *query) { return !*query || strstr(name, query); }
bool book_shelf_cache_lookup(const book_shelf_cache_t *cache, const char *path, uint32_t size,
                             int64_t modified, char *name, size_t nc, char *author, size_t ac) {
    (void)cache; (void)path; (void)size; (void)modified; (void)name; (void)nc; (void)author; (void)ac;
    return false;
}

static unsigned total_reads(void) {
    unsigned total = 0;
    for (unsigned id = 0; id < 32; ++id) total += payload_reads[id];
    return total;
}
static void reset_reads(void) {
    assert(!live_payload && !open_dirs);
    memset(payload_reads, 0, sizeof(payload_reads));
    memset(read_opens, 0, sizeof(read_opens));
}
static void seed(const char *path, unsigned i) {
    uint8_t data[PROGRESS_CAP] = { 'R', 'P', 'B', 2, 1, 0, 0, 0 };
    size_t path_len = strlen(path) + 1;
    data[8] = i; data[9] = i >> 8;
    data[10] = i % 251; data[14] = 24; data[15] = i % 101;
    uint32_t order = i + 1;
    for (unsigned j = 0; j < 4; ++j) data[16 + j] = order >> (8 * j);
    data[22] = path_len; data[23] = path_len >> 8;
    memcpy(data + PROGRESS_HEADER, path, path_len);
    assert(progress_store_put(path, data, PROGRESS_HEADER + path_len) == ESP_OK);
}
static bool no_flag(nvs_handle_t handle, const char *path) { (void)handle; (void)path; return false; }
static void scan_books(const book_shelf_scan_t *scan, const char *root, bool unreadable) {
    bool truncated = false, bad = false, skipped = false;
    files_read = 0;
    single_bucket = true;
    book_shelf_scan_dir(scan, root, false, 0, 0, &truncated, &bad, &skipped);
    single_bucket = false;
    assert(!truncated && bad == unreadable && !skipped && !open_dirs && !live_payload);
}
static void check_results(const book_shelf_scan_t *scan) {
    for (int i = 1; i < *scan->catalog.count; ++i) {
        book_shelf_entry_t *entry = &(*scan->catalog.entries)[i];
        book_progress_t expected;
        bool found = book_progress_load_handle(scan->progress, entry->path, entry->size, &expected);
        assert(found == entry->has_progress);
        assert(entry->pct == (found ? expected.pct : 0));
        assert(entry->chapter == (found ? expected.chapter : 0));
        assert(entry->recent == (found ? expected.last_open_s : 0));
    }
    assert((*scan->catalog.entries)[0].recent == 9999);
}
static bool cancel_collected(void *ctx) {
    const book_shelf_scan_t *scan = ctx;
    return *scan->catalog.count == 1001;
}
static bool cancel_loaded(void *ctx) { (void)ctx; return total_reads() >= 2; }

static bool cancel_after_ten(void *ctx) { return *(int *)ctx == 10; }

static void check_backfill_growth(book_shelf_scan_t scan, int n) {
    book_shelf_entry_t *expected = NULL;
    for (unsigned run = 0; run < 3; ++run) {
        book_shelf_entry_t *entries = NULL;
        size_t capacity = 0;
        int count = 0;
        bool truncated = false;
        scan.catalog = (book_shelf_catalog_t){ &entries, &count, &capacity };
        // 首次失败和扩容失败都走线性回退。 / Exercise both initial and growth OOM.
        fail_index_allocation = run;
        assert(book_shelf_scan_backfill(&scan, &truncated));
        assert(!truncated && !fail_index_allocation && count == n);
        if (!run) expected = entries;
        else {
            for (int i = 0; i < n; ++i) {
                assert(!strcmp(entries[i].path, expected[i].path));
                assert(entries[i].has_progress && entries[i].size == expected[i].size);
                assert(entries[i].pct == expected[i].pct && entries[i].chapter == expected[i].chapter);
                assert(entries[i].recent == expected[i].recent);
            }
            free(entries);
        }
    }
    free(expected);
    book_shelf_entry_t *entries = NULL;
    size_t capacity = 0;
    int count = 0;
    bool truncated = false;
    scan.catalog = (book_shelf_catalog_t){ &entries, &count, &capacity };
    scan.cancel = cancel_after_ten;
    scan.cancel_ctx = &count;
    assert(book_shelf_scan_backfill(&scan, &truncated) && count == 10 && !truncated);
    scan.cancel = NULL;
    fail_catalog_grow = true;
    assert(book_shelf_scan_backfill(&scan, &truncated) && truncated && count == (int)capacity);
    fail_catalog_grow = false;
    truncated = false;
    assert(book_shelf_scan_backfill(&scan, &truncated) && !truncated && count == n);
    free(entries);
}

typedef struct {
    const char *path;
    uint32_t size;
    bool found;
    book_progress_t value;
} query_t;
static bool query_path(size_t index, const char **path, uint32_t *size, void *ctx) {
    query_t *queries = ctx;
    *path = queries[index].path;
    *size = queries[index].size;
    return true;
}
static void query_result(size_t index, const book_progress_t *progress, void *ctx) {
    query_t *queries = ctx;
    queries[index].found = progress != NULL;
    if (progress) queries[index].value = *progress;
}
static void check_paths(void) {
    query_t queries[] = {
        { .path = "/sdcard/batch-left/same.txt", .size = 1 },
        { .path = "/flash/batch-right/same.txt", .size = 1 },
        { .path = "/sdcard/batch-left/same.txt", .size = 2 },
        { .path = "/sdcard/batch-missing/same.txt", .size = 1 }
    };
    seed(queries[0].path, 20);
    seed(queries[1].path, 40);
    reset_reads();
    single_bucket = true;
    book_progress_load_batch(0, 4, query_path, query_result, queries);
    single_bucket = false;
    assert(!live_payload);
    assert(queries[0].found && queries[0].value.chapter == 20);
    assert(queries[1].found && queries[1].value.chapter == 40);
    assert(!queries[2].found && !queries[3].found);
    for (unsigned id = 0; id < 32; ++id) assert(payload_reads[id] <= 1);
}

static void check_short_legacy(void) {
    query_t queries[] = {
        { .path = "/sdcard/batch/short.txt", .size = 1 },
        { .path = "/sdcard/batch/valid.txt", .size = 1 }
    };
    seed(queries[0].path, 62);
    uint8_t raw[PROGRESS_CAP];
    size_t len;
    assert(!progress_store_get(queries[0].path, raw, &len));
    to_legacy(queries[0].path);
    seed(queries[1].path, 63);
    to_legacy(queries[1].path);
    char key[11]; progress_key(queries[0].path, key);
    // 每个截断长度与超长旧记录都必须返回空结果，且不影响后续有效记录或失败输出。
    // Every truncation and oversized legacy row must return no result without affecting later valid rows or failed outputs.
    for (unsigned unavailable = 0; unavailable < 2; ++unavailable) {
        mount_error = unavailable ? ESP_FAIL : ESP_OK;
        for (size_t n = 0; n < len; ++n) {
            assert(!nvs_set_blob(1, key, raw, n));
            queries[0].found = true;
            queries[0].value.file_size = UINT32_MAX;
            queries[1].found = false;
            book_progress_load_batch(1, 2, query_path, query_result, queries);
            assert(!queries[0].found && queries[0].value.file_size == UINT32_MAX);
            assert(queries[1].found && queries[1].value.chapter == 63);
        }
        uint8_t oversized[PROGRESS_CAP + 1] = {0};
        assert(!nvs_set_blob(1, key, oversized, sizeof(oversized)));
        queries[0].found = true;
        book_progress_load_batch(1, 2, query_path, query_result, queries);
        assert(!queries[0].found && queries[0].value.file_size == UINT32_MAX);
        assert(queries[1].found && queries[1].value.chapter == 63);
        assert(!nvs_set_blob(1, key, raw, len));
        book_progress_load_batch(1, 2, query_path, query_result, queries);
        assert(queries[0].found && queries[0].value.chapter == 62);
        assert(queries[1].found && queries[1].value.chapter == 63);
    }
    mount_error = ESP_OK;
}

int main(void) {
    assert(book_storage_regression() == 0);
    char work[] = "/tmp/mogo-progress-batch-XXXXXX", root[BOOK_STORE_PATH_MAX], path[BOOK_STORE_PATH_MAX];
    assert(mkdtemp(work) && !chdir(work));
    snprintf(root, sizeof(root), "%s/books", work);
    assert(!mkdir(root, 0700));
    book_shelf_entry_t *entries = NULL;
    int count = 0;
    size_t capacity = 0;
    book_shelf_scan_t scan = { .catalog = { &entries, &count, &capacity }, .query = "",
        .progress = 1, .progress_checked = true, .favorite_read = no_flag, .hidden_read = no_flag };
    unsigned seeded = 0;
    const unsigned sizes[] = { 100, 500, 1000 };
    for (unsigned test = 0; test < 3; ++test) {
        unsigned n = sizes[test];
        for (; seeded < n; ++seeded) {
            snprintf(path, sizeof(path), "%s/books/%04u.txt", work, seeded);
            FILE *f = fopen(path, "wb"); assert(f && fputc('x', f) != EOF && !fclose(f));
            seed(path, seeded);
        }
        count = 0;
        assert(book_shelf_catalog_reserve(&scan.catalog));
        entries[count++] = (book_shelf_entry_t){ .recent = 9999 };
        reset_reads();
        scan_books(&scan, root, false);
        assert(count == (int)n + 1);
        unsigned buckets = total_reads();
        for (unsigned id = 0; id < 32; ++id) assert(payload_reads[id] <= 1 && read_opens[id] <= 1);
        assert(buckets > 0 && buckets <= 32);
        check_results(&scan);
        assert(total_reads() == buckets + n);
        bool truncated = false;
        path_comparisons = 0;
        assert(!book_shelf_scan_backfill(&scan, &truncated) && !truncated);
        unsigned indexed = path_comparisons;
        assert(indexed <= 8 * n);
        fail_index_allocation = 1;
        path_comparisons = 0;
        assert(!book_shelf_scan_backfill(&scan, &truncated) && !truncated && !fail_index_allocation);
        printf("backfill %u: %u linear, %u indexed path comparisons\n", n, path_comparisons, indexed);
        assert(path_comparisons == n * (n + 3) / 2);
        printf("batch shelf %u: %u whole-bucket reads, scalar %u, identical results\n", n, buckets, n);
    }
    check_backfill_growth(scan, 1000);
    // 首次分配仅针对分组索引；失败后真实读取应退化为逐本，但结果不变。
    // The first allocation is the grouping index; failure must cause real per-book reads with identical results.
    count = 1; reset_reads(); fail_group = true;
    scan_books(&scan, root, false);
    assert(!fail_group && count == 1001 && total_reads() == 1000);
    check_results(&scan);

    // 旧记录和大小不匹配沿用单本优先级；坏桶只影响同桶。
    // Legacy rows and size mismatches retain scalar precedence; damage stays bucket-local.
    snprintf(path, sizeof(path), "%s/books/0000.txt", work); to_legacy(path);
    latest->data[3] = 1;
    query_t old = { .path = path, .size = 1 };
    book_progress_load_batch(0, 1, query_path, query_result, &old); assert(!old.found);
    book_progress_load_batch(1, 1, query_path, query_result, &old);
    assert(old.found && old.value.last_open_s == 0);
    snprintf(path, sizeof(path), "%s/books/0001.txt", work);
    uint8_t raw[PROGRESS_CAP]; size_t len;
    assert(!progress_store_get(path, raw, &len));
    char key[11]; progress_key(path, key); assert(!nvs_set_blob(1, key, raw, len));
    raw[15] = 101; assert(!progress_store_put(path, raw, len));
    query_t invalid = { .path = path, .size = 1 };
    book_progress_load_batch(1, 1, query_path, query_result, &invalid); assert(!invalid.found);
    snprintf(path, sizeof(path), "%s/books/0002.txt", work);
    assert(!progress_store_get(path, raw, &len)); raw[4] = 2; progress_key(path, key);
    assert(!nvs_set_blob(1, key, raw, len));
    FILE *f = fopen(path, "ab"); assert(f && fputc('y', f) != EOF && !fclose(f));
    invalid = (query_t){ .path = path, .size = 2 };
    book_progress_load_batch(1, 1, query_path, query_result, &invalid); assert(!invalid.found);
    snprintf(path, sizeof(path), "%s/books/0003.txt", work);
    assert(!progress_store_get(path, raw, &len)); progress_key(path, key);
    assert(!nvs_set_blob(1, key, raw, len));
    char dat[40]; snprintf(dat, sizeof(dat), "progress/%02x.dat", bucket(path));
    f = fopen(dat, "r+b"); assert(f && !fseek(f, 4, SEEK_SET)); int seal = fgetc(f);
    assert(seal != EOF && !fseek(f, 4, SEEK_SET) && fputc(seal ^ 1, f) != EOF && !fclose(f));
    count = 1; reset_reads(); scan_books(&scan, root, false);
    for (unsigned id = 0; id < 32; ++id) assert(payload_reads[id] <= 1);
    check_results(&scan);
    f = fopen(dat, "r+b"); assert(f && !fseek(f, 4, SEEK_SET) && fputc(seal, f) != EOF && !fclose(f));

    // 分组前取消不读桶；处理中取消释放当前桶，失卡关闭全部目录并保留已收集条目。
    // Cancellation before grouping reads no buckets; cancellation in flight frees its bucket, media loss closes every directory and retains collected entries.
    count = 1; reset_reads(); scan.cancel = cancel_collected; scan.cancel_ctx = &scan;
    scan_books(&scan, root, false); assert(count == 1001 && !total_reads());
    count = 1; reset_reads(); scan.cancel = cancel_loaded;
    scan_books(&scan, root, false); assert(count == 1001 && total_reads() == 2);
    scan.cancel = NULL; loss_after = 10; count = 1; reset_reads();
    scan_books(&scan, root, true); assert(count == 11); check_results(&scan); loss_after = -1;
    // 历史补入不覆盖已有前缀，重复补入不新增；尺寸改变仍不能从历史恢复。
    // History backfill preserves existing entries and stays idempotent; changed sizes never resume from history.
    book_shelf_entry_t prefix[11]; memcpy(prefix, entries, sizeof(prefix));
    bool truncated = false;
    assert(book_shelf_scan_backfill(&scan, &truncated) && !truncated);
    assert(!memcmp(prefix, entries, sizeof(prefix)) && count <= 1001);
    assert(!book_shelf_scan_backfill(&scan, &truncated) && !truncated);
    mount_error = ESP_FAIL; count = 1; reset_reads();
    scan_books(&scan, root, false); assert(count == 1001 && !total_reads()); check_results(&scan); mount_error = 0;

    check_paths();
    check_short_legacy();
    free(entries);
    for (unsigned i = 0; i < seeded; ++i) {
        snprintf(path, sizeof(path), "%s/books/%04u.txt", work, i); assert(!unlink(path));
    }
    assert(!rmdir(root) && !progress_stage_begin() && !progress_stage_finish() && !rmdir("progress"));
    assert(!chdir("/") && !rmdir(work));
    puts("batch progress: grouping OOM, legacy truncations, damaged bucket, size, cancellation and media loss passed");
    return 0;
}
