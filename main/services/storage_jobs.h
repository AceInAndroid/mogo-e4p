/*
 * 中文：关机图片、选图、封面、头像与迷你书库文件任务的同步交还入口；由单一 UI 调度任务调用。
 * English: Synchronous handoff for shutdown art, picker, cover, avatar and mini-library file jobs, called by the UI scheduling task.
 */
#pragma once
#include <stdbool.h>
#include "book_annotation_store.h"

/// 先交还 CloudZao 接收任务，再等待关机图片、锁屏选图、封面、头像与迷你书库；任一步失败立即返回 false，timeout_ms 分别传给每个任务。
/// Stop the CloudZao receive worker, then wait for shutdown art, lock images, covers, avatars and the mini library; return false at the first failure and pass timeout_ms to each job.
/// 只交还这些文件任务；调用方仍负责阅读预绘、传输、OTA 及介质状态的门控。
/// Quiesce only these file jobs; callers still gate reader prefetch, transfers, OTA and media state.
bool storage_jobs_quiesce(unsigned timeout_ms);

/// 以快照异步导出，换书不会影响正在写入的文件。/ Export an immutable snapshot so navigating away does not affect the current write.
esp_err_t storage_jobs_export_annotations(const book_annotation_store_t *store, const char *title,
        uint32_t now, book_annotation_title_fn chapter_title, void *context);
bool storage_jobs_annotation_export_result(esp_err_t *out);
bool storage_jobs_annotation_export_quiesce(unsigned timeout_ms);
