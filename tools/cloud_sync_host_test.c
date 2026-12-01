/*
 * SPDX-FileCopyrightText: 2026 mogo-e4p contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：cloud_sync_service URL 校验、6 位码配对 JSON 解析、轮询列表解析与自动间隔换算宿主回归测试。
 * English: Host unit tests for cloud_sync_service URL validation, pairing JSON parsing, poll parsing and intervals.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "cloud_sync_service.h"
#include "psa/crypto.h"

int psa_crypto_init(void) { return PSA_SUCCESS; }

int main(void) {
    /* URL validation */
    assert(cloud_sync_valid_url("https://cloud.inkflow.zhangbing.tech"));
    assert(cloud_sync_valid_url("https://example.com:8443/api"));
    assert(!cloud_sync_valid_url(NULL));
    assert(!cloud_sync_valid_url("http://insecure.example.com"));
    assert(!cloud_sync_valid_url("https://"));
    assert(!cloud_sync_valid_url("https://bad host.com"));
    assert(!cloud_sync_valid_url("https://example.com\n"));

    /* Pair request reply parsing */
    cloud_sync_pair_reply_t pair = {0};
    const char *pair_json = "{\"ok\":true,\"code\":\"482910\",\"device_secret\":\"sec_abc123\",\"expires_in\":600,\"poll_interval\":3}";
    assert(cloud_sync_parse_pair_reply(pair_json, strlen(pair_json), &pair));
    assert(strcmp(pair.code, "482910") == 0);
    assert(strcmp(pair.device_secret, "sec_abc123") == 0);
    assert(pair.expires_in == 600);
    assert(pair.poll_interval == 3);

    const char *bad_pair = "{\"ok\":true,\"code\":\"12ab\",\"device_secret\":\"sec\"}";
    assert(!cloud_sync_parse_pair_reply(bad_pair, strlen(bad_pair), &pair));

    /* Pair poll pending vs bound */
    cloud_sync_claim_reply_t claim = {0};
    const char *pending_json = "{\"ok\":true,\"status\":\"pending\"}";
    assert(cloud_sync_parse_claim_reply(pending_json, strlen(pending_json), &claim));
    assert(!claim.bound);

    const char *bound_json =
        "{\"ok\":true,\"status\":\"bound\",\"device_id\":42,\"access_token\":\"at_xyz\",\"refresh_token\":\"rt_uvw\","
        "\"ble_secret\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\",\"account_hint\":\"138****8000\"}";
    assert(cloud_sync_parse_claim_reply(bound_json, strlen(bound_json), &claim));
    assert(claim.bound);
    assert(claim.device_id == 42);
    assert(strcmp(claim.access_token, "at_xyz") == 0);
    assert(strcmp(claim.refresh_token, "rt_uvw") == 0);
    assert(strcmp(claim.ble_secret, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef") == 0);
    assert(strcmp(claim.account_hint, "138****8000") == 0);

    const char *incomplete_bound = "{\"status\":\"bound\",\"access_token\":\"at_only\"}";
    assert(!cloud_sync_parse_claim_reply(incomplete_bound, strlen(incomplete_bound), &claim));

    /* Sync poll items parsing */
    cloud_sync_poll_item_t items[4] = {0};
    const char *poll_json =
        "{\"items\":["
        "{\"task_id\":\"job-1\",\"kind\":\"standby_wallpaper\",\"sha256\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\","
        "\"size\":12345,\"filename\":\"wp01.jpg\",\"apply_immediately\":true,\"download_url\":\"https://r2.example.com/obj1\"},"
        "{\"task_id\":\"job-2\",\"kind\":\"ota_firmware\",\"sha256\":\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\","
        "\"size\":2048,\"filename\":\"fw.bin\",\"apply_immediately\":false,\"params\":{\"target_version\":\"1.2.3\"},\"download_url\":\"https://r2.example.com/ota.bin\"}"
        "]}";
    size_t count = cloud_sync_parse_poll_items(poll_json, strlen(poll_json), items, 4);
    assert(count == 2);
    assert(strcmp(items[0].envelope.task_id, "job-1") == 0);
    assert(items[0].envelope.kind == SYNC_KIND_STANDBY_WALLPAPER);
    assert(items[0].envelope.apply_immediately == true);
    assert(strcmp(items[0].envelope.filename, "wp01.jpg") == 0);
    assert(strcmp(items[0].download_url, "https://r2.example.com/obj1") == 0);
    assert(strcmp(items[1].envelope.task_id, "job-2") == 0);
    assert(items[1].envelope.kind == SYNC_KIND_OTA_FIRMWARE);
    assert(items[1].envelope.apply_immediately == false);
    assert(strcmp(items[1].envelope.filename, "fw.bin") == 0);
    assert(strcmp(items[1].envelope.target_version, "1.2.3") == 0);

    /* Interval seconds conversion */
    assert(cloud_sync_interval_seconds(CLOUD_SYNC_INTERVAL_OFF) == 0u);
    assert(cloud_sync_interval_seconds(CLOUD_SYNC_INTERVAL_ON_WAKE) == 0u);
    assert(cloud_sync_interval_seconds(CLOUD_SYNC_INTERVAL_30M) == 1800u);
    assert(cloud_sync_interval_seconds(CLOUD_SYNC_INTERVAL_2H) == 7200u);
    assert(cloud_sync_interval_seconds(CLOUD_SYNC_INTERVAL_6H) == 21600u);

    puts("PASS: cloud_sync URL validation, pairing JSON, poll parsing and intervals");
    return 0;
}
