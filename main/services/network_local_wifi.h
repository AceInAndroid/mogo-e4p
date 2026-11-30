#pragma once
#include "wifi_transfer.h"

/// 前台本地 Wi-Fi 操作：切换失败恢复原承载，扫描成功也恢复。/ Local Wi-Fi: restore the old bearer on failure and after a scan.
esp_err_t network_service_start_local_wifi(const wifi_transfer_cfg_t *cfg, uint32_t *session_id);
esp_err_t network_service_scan_wifi(wifi_transfer_network_t out[WIFI_TRANSFER_SCAN_MAX], size_t *count);

/// 仅在没有业务借用时停服。/ Stop only when no business lease borrows the radio.
bool network_service_stop_local_wifi(void);

/// 普通离页返回任务已接管；上传中拒绝。拔卡仍同步等待 HTTP 退出；保留业务借用的 STA。
/// Ordinary exit returns on task admission, rejecting uploads; media loss still joins HTTP. Preserve a borrowed STA.
bool network_service_stop_owned_wifi(uint32_t session_id, bool media_lost);
/// 退出未获准或停服失败时，按原会话编号重试。/ Retry refused or failed page stops by exact session ID.
void network_service_drop_owned_wifi(uint32_t session_id, bool media_lost);
