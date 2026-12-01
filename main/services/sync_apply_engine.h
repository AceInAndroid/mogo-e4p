/*
 * SPDX-FileCopyrightText: 2026 mogo-e4p contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：伴侣 App 统一同步信封解析、SHA-256 校验、原子落盘、设置应用与 USB-C 离线清单消费。
 * English: Unified companion sync envelope parsing, SHA-256 verification, atomic staging, setting application and USB-C offline inbox consumption.
 *
 * 冻结：不主动重启设备；OTA 固件仅检验并登记待用户确认，图片路径限制在允许目录内。
 * Frozen: Never reboot automatically; OTA images are inspected for explicit user confirmation, and image paths stay within allowed directories.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_ENVELOPE_MAX_BYTES 4096u
#define SYNC_INBOX_MAX_BYTES    16384u
#define SYNC_INBOX_MAX_ITEMS    16u
#define SYNC_IMAGE_MAX_BYTES    (20u * 1024u * 1024u)
#define SYNC_OTA_MAX_BYTES      (5u * 1024u * 1024u)

typedef enum {
    SYNC_KIND_UNKNOWN = 0,          ///< 未知类型 / Unknown kind
    SYNC_KIND_STANDBY_WALLPAPER,    ///< 待机壁纸 / Standby wallpaper
    SYNC_KIND_SHUTDOWN_WALLPAPER,   ///< 关机壁纸 / Shutdown wallpaper
    SYNC_KIND_LOCK_COVER,           ///< 锁屏透明书封 / Transparent lock cover
    SYNC_KIND_READER_BG,            ///< 阅读背景 / Reading background
    SYNC_KIND_OTA_FIRMWARE,         ///< 系统升级包 / OTA firmware image
} sync_kind_t;

typedef struct {
    sync_kind_t kind;               ///< 同步业务类型 / Sync item kind
    char task_id[40];               ///< 任务标识 / Task identifier
    char filename[128];             ///< 单段安全文件名 / Safe single-segment filename
    char sha256[65];                ///< 小写 64 位 SHA-256 / Lowercase 64-hex SHA-256
    uint64_t size;                  ///< 期望文件字节数 / Expected byte size
    bool apply_immediately;         ///< 是否立即应用到设置 / Apply to settings immediately
    bool fit_crop;                  ///< true=裁剪填满，false=完整显示 / true=crop fill, false=contain
    bool show_shutdown_hint;        ///< 关机画面是否显示底部提示 / Show boot hint on shutdown art
    char target_version[33];        ///< OTA 目标版本号 / Target OTA version string
} sync_envelope_t;

typedef struct {
    bool (*apply_standby_wallpaper)(const char *path, bool fit_crop);
    bool (*apply_shutdown_wallpaper)(const char *path, bool fit_crop, bool show_hint);
    bool (*apply_lock_cover)(const char *path, bool fit_crop);
    bool (*apply_reader_bg)(const char *path);
    bool (*stage_ota_firmware)(const char *path, char *out_version, size_t version_cap, char *out_msg, size_t msg_cap);
} sync_apply_ops_t;

typedef struct {
    esp_err_t error;
    bool applied;
    bool ota_ready;
    char target_path[288];
    char message[96];
} sync_apply_result_t;

typedef struct {
    unsigned total;
    unsigned succeeded;
    unsigned failed;
    bool ota_ready;
    char ota_version[33];
} sync_inbox_summary_t;

/// 解析单条同步信封 JSON 并校验字段、扩展名与大小上限。/ Parse and validate one sync envelope JSON object.
bool sync_envelope_parse_json(const char *json, size_t length, sync_envelope_t *out);

/// 将业务类型转为稳定字符串名。/ Convert sync kind to its stable wire string.
const char *sync_kind_name(sync_kind_t kind);

/// 计算目标落盘绝对路径；root_dir 一般为 "/sdcard"。/ Resolve the destination path under root_dir (typically "/sdcard").
bool sync_target_path(const char *root_dir, const sync_envelope_t *item, char *out, size_t cap);

/// 流式计算文件大小与 SHA-256 并与期望值比对。/ Stream-hash a file and verify its size and SHA-256 hex digest.
esp_err_t sync_verify_file_sha256(const char *path, const char *expected_hex, uint64_t expected_size);

/// 校验暂存文件、原子移入目标路径并按 ops 应用设置。/ Verify staged file, move atomically to target path, and apply via ops.
esp_err_t sync_apply_staged_file(const char *root_dir, const sync_envelope_t *item, const char *staged_path,
                                 const sync_apply_ops_t *ops, sync_apply_result_t *result);

/// 扫描并消费 `<root_dir>/.readpico/sync/inbox.json` 离线同步清单（用于 USB-C OTG 拔线重挂后）。
/// Scan and consume `<root_dir>/.readpico/sync/inbox.json` after USB-C OTG remount.
esp_err_t sync_inbox_process(const char *root_dir, const sync_apply_ops_t *ops, sync_inbox_summary_t *summary);

/// 获取固件默认的应用回调集（连接设置、关机壁纸与 OTA 检验）。/ Return default firmware callbacks wired to settings, shutdown art and OTA inspect.
const sync_apply_ops_t *sync_apply_firmware_ops(void);

#ifdef __cplusplus
}
#endif
