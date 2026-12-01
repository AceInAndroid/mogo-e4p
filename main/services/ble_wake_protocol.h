/*
 * SPDX-FileCopyrightText: 2026 mogo-e4p contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：BLE 低功耗唤醒与配网 GATT 帧格式、防重放 Nonce 与 HMAC-SHA256 鉴权。
 * English: BLE low-power wake/provisioning GATT frame format, anti-replay nonce and HMAC-SHA256 authentication.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_WAKE_SVC_UUID16      0xFF10u
#define BLE_WAKE_INFO_UUID16     0xFF11u
#define BLE_WAKE_CMD_UUID16      0xFF12u
#define BLE_WAKE_PROTO_VERSION   1u
#define BLE_WAKE_SECRET_BYTES    32u
#define BLE_WAKE_HMAC_BYTES      32u
#define BLE_WAKE_SSID_MAX        32u
#define BLE_WAKE_PASS_MAX        64u
#define BLE_WAKE_FRAME_MAX       148u

typedef enum {
    BLE_WAKE_CMD_NONE           = 0, ///< 无效命令 / Invalid command
    BLE_WAKE_CMD_WAKE_LAN       = 1, ///< 停 BLE 并启动 STA + mDNS 局域网直连 / Stop BLE and start STA + mDNS
    BLE_WAKE_CMD_WAKE_AP        = 2, ///< 停 BLE 并启动 mogo-XXXX 热点直连 / Stop BLE and start SoftAP
    BLE_WAKE_CMD_PROVISION_WIFI = 3, ///< 写入 2.4GHz Wi-Fi 凭据并启动局域网直连 / Provision Wi-Fi and start STA
} ble_wake_cmd_t;

typedef struct {
    ble_wake_cmd_t cmd;
    uint32_t nonce;
    char ssid[BLE_WAKE_SSID_MAX + 1u];
    char password[BLE_WAKE_PASS_MAX + 1u];
} ble_wake_request_t;

typedef struct {
    char device_id[16];
    char fw_version[16];
    uint8_t battery_percent;
    uint8_t flags; ///< bit0: bound, bit1: sd_mounted, bit2: wifi_configured
} ble_wake_info_t;

/// 构造带 HMAC-SHA256 签名的唤醒/配网请求帧；返回总字节数，失败返回 0。
/// Encode a signed wake/provisioning command frame with HMAC-SHA256; returns frame length or 0 on error.
size_t ble_wake_encode_request(const ble_wake_request_t *req, const uint8_t secret[BLE_WAKE_SECRET_BYTES],
                               uint8_t *out, size_t cap);

/// 解析并校验唤醒/配网请求帧（魔数、版本、Nonce 递增与常时间 HMAC-SHA256）；通过后更新 *last_nonce。
/// Decode and verify a wake/provisioning frame (magic, version, monotonic nonce and constant-time HMAC-SHA256).
bool ble_wake_decode_request(const uint8_t *frame, size_t len, const uint8_t secret[BLE_WAKE_SECRET_BYTES],
                             uint32_t *last_nonce, ble_wake_request_t *out);

/// 构造设备信息只读特征值载荷（紧凑 JSON，<= 128 字节）。
/// Encode the read-only device info characteristic payload (compact JSON, <= 128 bytes).
size_t ble_wake_encode_info(const ble_wake_info_t *info, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
