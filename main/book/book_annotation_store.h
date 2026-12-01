/* 中文：单书标注的同步存储接口，由 UI 串行调用。/ English: Synchronous per-book annotation storage owned by the UI task. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "book_annotation_format.h"

typedef struct {
    uint8_t *data;
    size_t bytes, capacity;
    uint32_t count, last_id;
    uint8_t hash[32];
    bool opened, internal;
} book_annotation_store_t;

typedef struct {
    book_annotation_hdr_t header;
    const char *quote, *note;
} book_annotation_view_t;

/// 句柄初始须清零，重复打开会释放旧内容。/ Zero-initialize the handle; reopening releases the previous book.
esp_err_t book_annotation_store_open(book_annotation_store_t *store, const char *book_path);
void book_annotation_store_close(book_annotation_store_t *store);
/// 游标从零开始，返回的字符串按长度读取，修改或关闭后失效。/ Start the cursor at zero; slices are length-delimited and expire on mutation or close.
bool book_annotation_store_next(const book_annotation_store_t *store, size_t *cursor, book_annotation_view_t *view);
/// id 为零时新增，更新时沿用原坐标及创建时间。/ Zero id inserts; updates retain the original anchors and creation time.
esp_err_t book_annotation_store_put(book_annotation_store_t *store, book_annotation_hdr_t *header,
                                     const char *quote, const char *note);
esp_err_t book_annotation_store_remove(book_annotation_store_t *store, uint32_t id);
esp_err_t book_annotation_store_prepare_move(const char *old_path, const char *new_path);
esp_err_t book_annotation_store_relocate(const char *old_path, const char *new_path);
esp_err_t book_annotation_store_forget(const char *book_path);
/// 目录名回调可选，字符串只在当前调用中使用。/ Optional chapter title callback, borrowed during this call.
typedef const char *(*book_annotation_title_fn)(void *context, uint16_t chapter);
esp_err_t book_annotation_store_export(const book_annotation_store_t *store, const char *title,
                                        uint32_t now, book_annotation_title_fn chapter_title, void *context);
