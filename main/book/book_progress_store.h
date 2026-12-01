// 内部 FAT 分桶进度；文件名不含用户路径，备份复用原 RPB 字节。/ Bucketed internal progress with path-free filenames and portable RPB bytes.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "book_path.h"
#include "esp_err.h"

#define PROGRESS_HEADER 24
#define PROGRESS_TIME_BYTES 4
#define PROGRESS_CAP (PROGRESS_HEADER + BOOK_STORE_PATH_MAX + PROGRESS_TIME_BYTES)

// RPB3 appends the reading seconds after the NUL-terminated path. RPB1/2 have no trailer.
static inline size_t progress_path_len(const uint8_t *row) {
    return row[22] + ((size_t)row[23] << 8);
}
void progress_key(const char* path, char key[11]);
bool progress_record_valid(const char* key, const uint8_t* data, size_t len);
/// 调用者先挂载内部卷；未找到与 I/O 或坏数据严格区分。/ Caller mounts first; distinguish absence from I/O and corruption.
esp_err_t progress_store_get(const char* path, uint8_t out[PROGRESS_CAP], size_t* len);
/// 路径按索引借用，NULL 终止；结果字节仅在回调期间有效，false 终止。
/// Borrow indexed paths, stopping on NULL; result bytes live only during the callback, false stops.
typedef const char* (*progress_store_path_fn)(size_t index, void* ctx);
typedef bool (*progress_store_result_fn)(
    size_t index, esp_err_t error, const uint8_t* data, size_t len, void* ctx);
/// 每次只载入一个所需桶；分组分配失败时逐本查询，回调不持有存储锁。
/// Load one requested bucket at a time; fall back to single gets on grouping OOM, callbacks run unlocked.
void progress_store_get_batch(size_t count, progress_store_path_fn path,
                              progress_store_result_fn result, void* ctx);
/// data 为空时删除，只修改同路径记录。/ A null value removes only the matching owner.
esp_err_t progress_store_put(const char* path, const uint8_t* data, size_t len);
typedef esp_err_t (*progress_store_visitor)(
    const char* key, const uint8_t* data, size_t len, void* ctx);
esp_err_t progress_store_visit(progress_store_visitor fn, void* ctx, bool skip_damaged);
/// 暂存完整替换历史；发布前不影响读取，重复键禁止。/ Stage a replacement without affecting reads; reject duplicate keys.
esp_err_t progress_stage_begin(void);
esp_err_t progress_stage_put(const uint8_t* data, size_t len);
void progress_stage_discard(void);
esp_err_t progress_stage_finish(void);
