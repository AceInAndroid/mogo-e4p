/*
 * SPDX-FileCopyrightText: 2026 mogo-e4p contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：BLE 唤醒/配网帧编解码与基于 PSA SHA-256 的常时间 HMAC-SHA256 校验。
 * English: BLE wake/provisioning frame codec and constant-time HMAC-SHA256 verification via PSA SHA-256.
 */
#include "ble_wake_protocol.h"

#include <stdio.h>
#include <string.h>

#include "psa/crypto.h"

// RFC 2104 HMAC-SHA256（基于标准 psa_hash_*，无需额外 MAC 驱动配置）。
// RFC 2104 HMAC-SHA256 built directly on psa_hash_* without extra MAC driver config.
static bool compute_hmac_sha256(const uint8_t key[BLE_WAKE_SECRET_BYTES],
                                const uint8_t *msg, size_t msg_len,
                                uint8_t out[BLE_WAKE_HMAC_BYTES]) {
    if (psa_crypto_init() != PSA_SUCCESS) return false;
    uint8_t ipad[64], opad[64];
    memset(ipad, 0x36u, sizeof(ipad));
    memset(opad, 0x5Cu, sizeof(opad));
    for (size_t i = 0; i < BLE_WAKE_SECRET_BYTES; ++i) {
        ipad[i] ^= key[i];
        opad[i] ^= key[i];
    }

    uint8_t inner[32];
    size_t inner_len = 0;
    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    bool ok = psa_hash_setup(&op, PSA_ALG_SHA_256) == PSA_SUCCESS &&
              psa_hash_update(&op, ipad, sizeof(ipad)) == PSA_SUCCESS &&
              psa_hash_update(&op, msg, msg_len) == PSA_SUCCESS &&
              psa_hash_finish(&op, inner, sizeof(inner), &inner_len) == PSA_SUCCESS &&
              inner_len == 32u;
    if (!ok) {
        psa_hash_abort(&op);
        return false;
    }

    psa_hash_operation_t op2 = PSA_HASH_OPERATION_INIT;
    size_t out_len = 0;
    ok = psa_hash_setup(&op2, PSA_ALG_SHA_256) == PSA_SUCCESS &&
         psa_hash_update(&op2, opad, sizeof(opad)) == PSA_SUCCESS &&
         psa_hash_update(&op2, inner, sizeof(inner)) == PSA_SUCCESS &&
         psa_hash_finish(&op2, out, BLE_WAKE_HMAC_BYTES, &out_len) == PSA_SUCCESS &&
         out_len == BLE_WAKE_HMAC_BYTES;
    if (!ok) psa_hash_abort(&op2);
    return ok;
}

static bool ct_equal(const uint8_t *a, const uint8_t *b, size_t n) {
    uint8_t diff = 0;
    for (size_t i = 0; i < n; ++i) diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

static bool valid_cmd(ble_wake_cmd_t cmd) {
    return cmd == BLE_WAKE_CMD_WAKE_LAN || cmd == BLE_WAKE_CMD_WAKE_AP || cmd == BLE_WAKE_CMD_PROVISION_WIFI;
}

static bool ascii_printable(const char *s, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20u || c > 0x7Eu) return false;
    }
    return true;
}

size_t ble_wake_encode_request(const ble_wake_request_t *req, const uint8_t secret[BLE_WAKE_SECRET_BYTES],
                               uint8_t *out, size_t cap) {
    if (!req || !secret || !out || !valid_cmd(req->cmd)) return 0;
    size_t ssid_len = 0, pass_len = 0;
    if (req->cmd == BLE_WAKE_CMD_PROVISION_WIFI) {
        ssid_len = strnlen(req->ssid, BLE_WAKE_SSID_MAX + 1u);
        pass_len = strnlen(req->password, BLE_WAKE_PASS_MAX + 1u);
        if (!ssid_len || ssid_len > BLE_WAKE_SSID_MAX || pass_len > BLE_WAKE_PASS_MAX) return 0;
        if (pass_len && !ascii_printable(req->password, pass_len)) return 0;
    }

    size_t header_len = 10u; // 'M','W', ver, cmd, nonce(4), ssid_len, pass_len
    size_t body_len = header_len + ssid_len + pass_len;
    size_t total_len = body_len + BLE_WAKE_HMAC_BYTES;
    if (total_len > cap || total_len > BLE_WAKE_FRAME_MAX) return 0;

    out[0] = 'M';
    out[1] = 'W';
    out[2] = BLE_WAKE_PROTO_VERSION;
    out[3] = (uint8_t)req->cmd;
    out[4] = (uint8_t)((req->nonce >> 24) & 0xFFu);
    out[5] = (uint8_t)((req->nonce >> 16) & 0xFFu);
    out[6] = (uint8_t)((req->nonce >> 8) & 0xFFu);
    out[7] = (uint8_t)(req->nonce & 0xFFu);
    out[8] = (uint8_t)ssid_len;
    out[9] = (uint8_t)pass_len;
    if (ssid_len) memcpy(out + header_len, req->ssid, ssid_len);
    if (pass_len) memcpy(out + header_len + ssid_len, req->password, pass_len);

    if (!compute_hmac_sha256(secret, out, body_len, out + body_len)) return 0;
    return total_len;
}

bool ble_wake_decode_request(const uint8_t *frame, size_t len, const uint8_t secret[BLE_WAKE_SECRET_BYTES],
                             uint32_t *last_nonce, ble_wake_request_t *out) {
    if (!frame || !secret || !out || len < 10u + BLE_WAKE_HMAC_BYTES || len > BLE_WAKE_FRAME_MAX) return false;
    if (frame[0] != 'M' || frame[1] != 'W' || frame[2] != BLE_WAKE_PROTO_VERSION) return false;

    ble_wake_cmd_t cmd = (ble_wake_cmd_t)frame[3];
    if (!valid_cmd(cmd)) return false;

    uint32_t nonce = ((uint32_t)frame[4] << 24) | ((uint32_t)frame[5] << 16) |
                     ((uint32_t)frame[6] << 8) | (uint32_t)frame[7];
    uint8_t ssid_len = frame[8];
    uint8_t pass_len = frame[9];

    if (cmd != BLE_WAKE_CMD_PROVISION_WIFI && (ssid_len || pass_len)) return false;
    if (cmd == BLE_WAKE_CMD_PROVISION_WIFI && (!ssid_len || ssid_len > BLE_WAKE_SSID_MAX || pass_len > BLE_WAKE_PASS_MAX)) {
        return false;
    }
    size_t body_len = 10u + (size_t)ssid_len + (size_t)pass_len;
    if (body_len + BLE_WAKE_HMAC_BYTES != len) return false;

    uint8_t expected[BLE_WAKE_HMAC_BYTES];
    if (!compute_hmac_sha256(secret, frame, body_len, expected)) return false;
    if (!ct_equal(expected, frame + body_len, BLE_WAKE_HMAC_BYTES)) return false;

    if (last_nonce && nonce <= *last_nonce) return false;
    if (pass_len && !ascii_printable((const char *)(frame + 10u + ssid_len), pass_len)) return false;

    memset(out, 0, sizeof(*out));
    out->cmd = cmd;
    out->nonce = nonce;
    if (ssid_len) memcpy(out->ssid, frame + 10u, ssid_len);
    if (pass_len) memcpy(out->password, frame + 10u + ssid_len, pass_len);
    if (last_nonce) *last_nonce = nonce;
    return true;
}

size_t ble_wake_encode_info(const ble_wake_info_t *info, char *out, size_t cap) {
    if (!info || !out || cap < 32u) return 0;
    int n = snprintf(out, cap, "{\"id\":\"%s\",\"ver\":\"%s\",\"bat\":%u,\"flags\":%u}",
                     info->device_id, info->fw_version, (unsigned)info->battery_percent, (unsigned)info->flags);
    return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
}
