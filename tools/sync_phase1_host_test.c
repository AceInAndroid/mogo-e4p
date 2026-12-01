/*
 * SPDX-FileCopyrightText: 2026 mogo-e4p contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：Phase 1 宿主回归测试：同步信封校验、SHA-256 原子落盘、USB-C inbox 批处理、mDNS 报文与 BLE 唤醒 HMAC。
 * English: Phase 1 host regression tests: sync envelope validation, SHA-256 staging, USB-C inbox, mDNS packet and BLE wake HMAC.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ble_wake_protocol.h"
#include "psa/crypto.h"
#include "sync_apply_engine.h"
#include "wifi_transfer_mdns.h"

int psa_crypto_init(void) { return PSA_SUCCESS; }

static int s_standby_calls, s_shutdown_calls, s_cover_calls, s_bg_calls, s_ota_calls;
static bool s_last_crop, s_last_hint;
static char s_last_path[288];

static bool mock_standby(const char *path, bool fit_crop) {
    ++s_standby_calls; s_last_crop = fit_crop; snprintf(s_last_path, sizeof(s_last_path), "%s", path); return true;
}
static bool mock_shutdown(const char *path, bool fit_crop, bool show_hint) {
    ++s_shutdown_calls; s_last_crop = fit_crop; s_last_hint = show_hint; snprintf(s_last_path, sizeof(s_last_path), "%s", path); return true;
}
static bool mock_cover(const char *path, bool fit_crop) {
    ++s_cover_calls; s_last_crop = fit_crop; snprintf(s_last_path, sizeof(s_last_path), "%s", path); return true;
}
static bool mock_bg(const char *path) {
    ++s_bg_calls; snprintf(s_last_path, sizeof(s_last_path), "%s", path); return true;
}
static bool mock_ota(const char *path, char *ver, size_t vcap, char *msg, size_t mcap) {
    ++s_ota_calls; snprintf(s_last_path, sizeof(s_last_path), "%s", path);
    snprintf(ver, vcap, "1.3.0"); snprintf(msg, mcap, "ready"); return true;
}

static const sync_apply_ops_t s_mock_ops = {
    .apply_standby_wallpaper = mock_standby,
    .apply_shutdown_wallpaper = mock_shutdown,
    .apply_lock_cover = mock_cover,
    .apply_reader_bg = mock_bg,
    .stage_ota_firmware = mock_ota,
};

static void sha256_hex(const char *data, size_t len, char out[65]) {
    uint8_t digest[32];
    size_t dlen = 0;
    assert(psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)data, len, digest, sizeof(digest), &dlen) == PSA_SUCCESS);
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < 32u; ++i) {
        out[i * 2u] = hex[(digest[i] >> 4) & 0x0Fu];
        out[i * 2u + 1u] = hex[digest[i] & 0x0Fu];
    }
    out[64] = '\0';
}

static void write_bytes(const char *path, const char *data, size_t len) {
    FILE *fp = fopen(path, "wb");
    assert(fp != NULL);
    assert(fwrite(data, 1, len, fp) == len);
    fclose(fp);
}

static void test_envelope_validation(void) {
    sync_envelope_t env = {0};
    const char *good =
        "{\"task_id\":\"t1\",\"kind\":\"standby_wallpaper\",\"filename\":\"lake.jpg\","
        "\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\","
        "\"size\":1024,\"apply_immediately\":true,\"params\":{\"fit_mode\":\"contain\"}}";
    assert(sync_envelope_parse_json(good, strlen(good), &env));
    assert(env.kind == SYNC_KIND_STANDBY_WALLPAPER);
    assert(strcmp(env.filename, "lake.jpg") == 0);
    assert(env.size == 1024u);
    assert(env.fit_crop == false);

    // 拒绝路径穿越、非法扩展名与超限大小。/ Reject path traversal, bad extension and oversized payload.
    const char *bad_path =
        "{\"kind\":\"standby_wallpaper\",\"filename\":\"../evil.jpg\","
        "\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\",\"size\":10}";
    assert(!sync_envelope_parse_json(bad_path, strlen(bad_path), &env));

    const char *bad_ext =
        "{\"kind\":\"ota_firmware\",\"filename\":\"fw.jpg\","
        "\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\",\"size\":10}";
    assert(!sync_envelope_parse_json(bad_ext, strlen(bad_ext), &env));

    const char *bad_size =
        "{\"kind\":\"ota_firmware\",\"filename\":\"fw.bin\","
        "\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\",\"size\":99999999}";
    assert(!sync_envelope_parse_json(bad_size, strlen(bad_size), &env));
}

static void test_apply_and_inbox(void) {
    char root_tmpl[] = "/tmp/mogo-sync-test-XXXXXX";
    char *root = mkdtemp(root_tmpl);
    assert(root != NULL);

    char dir[256];
    snprintf(dir, sizeof(dir), "%s/.readpico", root); assert(mkdir(dir, 0755) == 0);
    snprintf(dir, sizeof(dir), "%s/.readpico/sync", root); assert(mkdir(dir, 0755) == 0);

    const char *img_data = "fake-jpeg-payload-684x1216";
    const char *ota_data = "fake-esp32s31-ota-binary";
    char img_sha[65], ota_sha[65];
    sha256_hex(img_data, strlen(img_data), img_sha);
    sha256_hex(ota_data, strlen(ota_data), ota_sha);

    char staged_wp[288], staged_bg[288], staged_ota[288], inbox[288];
    snprintf(staged_wp, sizeof(staged_wp), "%s/.readpico/sync/wp.jpg", root);
    snprintf(staged_bg, sizeof(staged_bg), "%s/.readpico/sync/bg.png", root);
    snprintf(staged_ota, sizeof(staged_ota), "%s/.readpico/sync/fw.bin", root);
    snprintf(inbox, sizeof(inbox), "%s/.readpico/sync/inbox.json", root);

    write_bytes(staged_wp, img_data, strlen(img_data));
    write_bytes(staged_bg, img_data, strlen(img_data));
    write_bytes(staged_ota, ota_data, strlen(ota_data));

    // 校验错误 SHA-256 应拒绝。/ Wrong SHA-256 must be rejected.
    sync_envelope_t bad_env = {
        .kind = SYNC_KIND_LOCK_COVER, .filename = "wp.jpg", .size = strlen(img_data), .apply_immediately = true,
    };
    memset(bad_env.sha256, '0', 64);
    bad_env.sha256[64] = '\0';
    sync_apply_result_t bad_res = {0};
    assert(sync_apply_staged_file(root, &bad_env, staged_wp, &s_mock_ops, &bad_res) == ESP_ERR_INVALID_CRC);

    // 通过 USB-C inbox.json 批量应用壁纸、阅读背景、OTA，并混入 1 条无效项。
    // Batch-apply wallpaper, reader bg, OTA plus one invalid entry via USB-C inbox.json.
    char inbox_json[2048];
    snprintf(inbox_json, sizeof(inbox_json),
             "{\"items\":["
             "{\"kind\":\"shutdown_wallpaper\",\"filename\":\"wp.jpg\",\"sha256\":\"%s\",\"size\":%zu,\"params\":{\"fit_mode\":\"contain\",\"show_shutdown_hint\":false}},"
             "{\"kind\":\"reader_bg\",\"filename\":\"bg.png\",\"sha256\":\"%s\",\"size\":%zu},"
             "{\"kind\":\"ota_firmware\",\"filename\":\"fw.bin\",\"sha256\":\"%s\",\"size\":%zu,\"params\":{\"target_version\":\"1.3.0\"}},"
             "{\"kind\":\"invalid_kind\",\"filename\":\"x.jpg\",\"sha256\":\"%s\",\"size\":1}"
             "]}",
             img_sha, strlen(img_data), img_sha, strlen(img_data), ota_sha, strlen(ota_data), img_sha);
    write_bytes(inbox, inbox_json, strlen(inbox_json));

    sync_inbox_summary_t summary = {0};
    assert(sync_inbox_process(root, &s_mock_ops, &summary) == ESP_OK);
    assert(summary.total == 4u);
    assert(summary.succeeded == 3u);
    assert(summary.failed == 1u);
    assert(summary.ota_ready == true);
    assert(strcmp(summary.ota_version, "1.3.0") == 0);
    assert(s_shutdown_calls == 1 && s_bg_calls == 1 && s_ota_calls == 1);
    assert(s_last_crop == false && s_last_hint == false);

    // inbox.json 消费后应已被删除，防止重放。/ inbox.json must be removed after consumption.
    struct stat st = {0};
    assert(stat(inbox, &st) != 0);
}

static void test_mdns_packet(void) {
    wifi_mdns_service_t svc = {
        .instance = "mogo-A1B2",
        .host = "mogo-a1b2",
        .fw_version = "1.2.4",
        .ipv4 = {192, 168, 1, 42},
        .port = 80u,
        .ttl = 120u,
    };
    uint8_t pkt[WIFI_MDNS_PACKET_MAX];
    size_t len = wifi_mdns_build_announce(&svc, pkt, sizeof(pkt));
    assert(len > 80u && len < WIFI_MDNS_PACKET_MAX);
    // Flags = 0x8400 (QR=1, AA=1), ANCOUNT = 4
    assert(pkt[2] == 0x84u && pkt[3] == 0x00u);
    assert(pkt[6] == 0x00u && pkt[7] == 0x04u);
    // 末尾 4 字节应为 A 记录的 IPv4 地址。/ Last 4 bytes must be the IPv4 address of the A record.
    assert(pkt[len - 4u] == 192u && pkt[len - 3u] == 168u && pkt[len - 2u] == 1u && pkt[len - 1u] == 42u);
}

static void test_ble_wake_protocol(void) {
    uint8_t secret[BLE_WAKE_SECRET_BYTES];
    for (size_t i = 0; i < sizeof(secret); ++i) secret[i] = (uint8_t)(0xA0u + i);

    ble_wake_request_t req = {
        .cmd = BLE_WAKE_CMD_PROVISION_WIFI,
        .nonce = 42u,
        .ssid = "HomeWiFi-2.4G",
        .password = "secret1234",
    };
    uint8_t frame[BLE_WAKE_FRAME_MAX];
    size_t flen = ble_wake_encode_request(&req, secret, frame, sizeof(frame));
    assert(flen > 42u);

    uint32_t last_nonce = 10u;
    ble_wake_request_t decoded = {0};
    assert(ble_wake_decode_request(frame, flen, secret, &last_nonce, &decoded));
    assert(decoded.cmd == BLE_WAKE_CMD_PROVISION_WIFI);
    assert(decoded.nonce == 42u);
    assert(last_nonce == 42u);
    assert(strcmp(decoded.ssid, "HomeWiFi-2.4G") == 0);
    assert(strcmp(decoded.password, "secret1234") == 0);

    // 重放旧 Nonce 必须被拦截。/ Replaying the same nonce must fail.
    assert(!ble_wake_decode_request(frame, flen, secret, &last_nonce, &decoded));

    // 篡改 1 bit 载荷必须 HMAC 校验失败。/ Flipping 1 bit must fail HMAC.
    frame[12] ^= 0x01u;
    uint32_t fresh_nonce = 0u;
    assert(!ble_wake_decode_request(frame, flen, secret, &fresh_nonce, &decoded));

    ble_wake_info_t info = {.device_id = "mogo-A1B2", .fw_version = "1.2.4", .battery_percent = 88u, .flags = 7u};
    char info_json[128];
    size_t ilen = ble_wake_encode_info(&info, info_json, sizeof(info_json));
    assert(ilen > 0 && strstr(info_json, "\"id\":\"mogo-A1B2\"") != NULL);
}

int main(void) {
    test_envelope_validation();
    test_apply_and_inbox();
    test_mdns_packet();
    test_ble_wake_protocol();
    printf("sync_phase1_host_test: ALL PASS\n");
    return 0;
}
