/*
 * SPDX-FileCopyrightText: 2026 mogo-e4p contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：伴侣云同步服务：独立 NVS 命名空间、6 位码配对绑定、手动与清醒态间隔云拉取及生命周交还。
 * English: Companion cloud sync service: isolated NVS namespace, 6-digit pairing, manual/awake-interval polling and lifecycle handoff.
 *
 * 冻结：令牌与 BLE 密钥仅存本机 NVS `"mogo_cloud"`，不入普通配置备份与日志；未绑定前不发起自动云同步。
 * Frozen: Tokens and BLE secret stay in local NVS `"mogo_cloud"`, excluded from backups and logs; never auto-poll while unbound.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "sync_apply_engine.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CLOUD_SYNC_DEFAULT_URL "https://cloud.inkflow.zhangbing.tech"
#define CLOUD_SYNC_URL_MAX     160u
#define CLOUD_SYNC_TOKEN_MAX   96u
#define CLOUD_SYNC_HINT_MAX    64u
#define CLOUD_SYNC_POLL_ITEMS  8u

typedef enum {
    CLOUD_SYNC_IDLE = 0,
    CLOUD_SYNC_PAIRING,
    CLOUD_SYNC_POLLING,
    CLOUD_SYNC_DOWNLOADING,
    CLOUD_SYNC_DONE,
    CLOUD_SYNC_ERROR,
} cloud_sync_state_t;

typedef enum {
    CLOUD_SYNC_INTERVAL_OFF = 0,      ///< 仅手动同步 / Manual only
    CLOUD_SYNC_INTERVAL_ON_WAKE = 1,  ///< 每次亮屏联网后检查一次 / Once per awake Wi-Fi session
    CLOUD_SYNC_INTERVAL_30M = 2,      ///< 每 30 分钟 / Every 30 minutes
    CLOUD_SYNC_INTERVAL_2H = 3,       ///< 每 2 小时 / Every 2 hours
    CLOUD_SYNC_INTERVAL_6H = 4,       ///< 每 6 小时 / Every 6 hours
    CLOUD_SYNC_INTERVAL_COUNT,
} cloud_sync_interval_t;

typedef struct {
    bool bound;
    bool busy;
    cloud_sync_state_t state;
    char pair_code[7];
    uint16_t pair_remaining_s;
    char account_hint[CLOUD_SYNC_HINT_MAX];
    char server_url[CLOUD_SYNC_URL_MAX];
    cloud_sync_interval_t interval;
    bool ble_wake_enabled;
    uint32_t last_sync_utc;
    unsigned last_applied;
    bool ota_ready;
    char ota_version[33];
    char message[96];
} cloud_sync_status_t;

typedef struct {
    sync_envelope_t envelope;
    char download_url[512];
} cloud_sync_poll_item_t;

typedef struct {
    char code[7];
    char device_secret[96];
    unsigned expires_in;
    unsigned poll_interval;
} cloud_sync_pair_reply_t;

typedef struct {
    bool bound;
    int64_t device_id;
    char access_token[CLOUD_SYNC_TOKEN_MAX];
    char refresh_token[CLOUD_SYNC_TOKEN_MAX];
    char ble_secret[65];
    char account_hint[CLOUD_SYNC_HINT_MAX];
} cloud_sync_claim_reply_t;

/// 初始化并读取 NVS 绑定状态。/ Initialize and load persisted binding state from NVS.
void cloud_sync_init(void);

/// 读取当前云同步状态快照（无 I/O、线程安全）。/ Read thread-safe status snapshot without I/O.
cloud_sync_status_t cloud_sync_status(void);

/// 启动 6 位绑定码申请与轮询。/ Start 6-digit pairing request and polling worker.
esp_err_t cloud_sync_start_pair(void);

/// 发起云端拉取同步（manual=true 允许拉起无线，false 仅借用已就绪网络）。
/// Start cloud poll and apply worker (manual may bring up radio; automatic borrows ready network only).
esp_err_t cloud_sync_start_sync(bool manual);

/// 主循环空闲周期调度自动同步（需已绑定且 interval > 0）。
/// Periodic auto-sync hook called from app_loop when idle (requires bound && interval > 0).
void cloud_sync_auto_poll(bool network_idle, int64_t now_ms, uint32_t utc_now);

/// 取消在途配对或同步任务。/ Cancel active pairing or sync worker.
void cloud_sync_cancel(void);

/// 同步等待后台任务交还网络与 TF 卡句柄（锁屏/关机/USB 前调用）。
/// Synchronously wait for worker handoff before sleep, poweroff or USB export.
bool cloud_sync_quiesce(unsigned timeout_ms);

/// TF 卡拔出时取消任务并清理挂起状态。/ Abort card writes on media loss.
void cloud_sync_media_lost(void);

/// 解绑当前设备并清空本地令牌与 BLE 密钥（保留 server_url）。
/// Unbind device and clear local tokens and BLE secret while keeping server_url.
esp_err_t cloud_sync_unbind(void);

/// 保存云同步服务器 HTTPS 基地址。/ Persist HTTPS base URL for the cloud server.
esp_err_t cloud_sync_set_server_url(const char *url);

/// 保存自动同步间隔档位。/ Persist automatic sync interval preset.
esp_err_t cloud_sync_set_interval(cloud_sync_interval_t interval);

/// 保存 BLE 低功耗唤醒开关。/ Persist BLE wake enablement preference.
esp_err_t cloud_sync_set_ble_wake(bool enabled);

/// 校验服务器基地址是否合法 HTTPS URL。/ Validate that url is a well-formed HTTPS base URL.
bool cloud_sync_valid_url(const char *url);

/// 解析 `POST /api/v1/device/pair/request` 响应 JSON。/ Parse pair/request JSON response.
bool cloud_sync_parse_pair_reply(const char *json, size_t len, cloud_sync_pair_reply_t *out);

/// 解析 `POST /api/v1/device/pair/poll` 响应 JSON。/ Parse pair/poll JSON response.
bool cloud_sync_parse_claim_reply(const char *json, size_t len, cloud_sync_claim_reply_t *out);

/// 解析 `GET /api/v1/sync/poll` 响应 JSON，返回条目数。/ Parse sync/poll JSON items array.
size_t cloud_sync_parse_poll_items(const char *json, size_t len, cloud_sync_poll_item_t *out, size_t cap);

/// 将设备端 `sync_interval` 转为秒数（ON_WAKE 返回 0）。/ Convert interval enum to seconds (0 for ON_WAKE/OFF).
uint32_t cloud_sync_interval_seconds(cloud_sync_interval_t interval);

#ifdef __cplusplus
}
#endif
