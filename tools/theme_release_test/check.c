// 对真实固件验签器执行兼容性、时限和回滚回归。/ Exercise the actual firmware verifier, expiry and rollback floor.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "nvs.h"
#include "theme_bg_release.h"
static uint64_t floor_version, pending;
static bool fail_commit;
int nvs_open(const char* ns, int mode, nvs_handle_t* h) {
    assert(!strcmp(ns, "theme_release") && mode == NVS_READWRITE);
    *h = 1;
    return ESP_OK;
}
int nvs_get_u64(nvs_handle_t h, const char* k, uint64_t* v) {
    assert(h == 1 && !strcmp(k, "version"));
    *v = floor_version;
    return *v ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}
int nvs_set_u64(nvs_handle_t h, const char* k, uint64_t v) {
    assert(h == 1 && !strcmp(k, "version"));
    pending = v;
    return ESP_OK;
}
int nvs_commit(nvs_handle_t h) {
    assert(h == 1);
    if (fail_commit) return -1;
    floor_version = pending;
    return ESP_OK;
}
void nvs_close(nvs_handle_t h) {
    assert(h == 1);
}
int main(int argc, char** argv) {
    assert(argc == 3);
    FILE* file = fopen(argv[1], "rb");
    assert(file);
    char wire[THEME_RELEASE_LIMIT + 1] = { 0 };
    size_t n = fread(wire, 1, sizeof(wire) - 1, file);
    fclose(file);
    theme_bg_release_t r;
    assert(theme_bg_release_verify(wire, n, argv[2], 1800000000, &r));
    assert(
        r.version == 123 && r.count == 1 &&
        theme_bg_release_hash_matches("city", theme_bg_release_digest(&r, "city")));
    assert(!theme_bg_release_hash_matches("unexpected", r.catalog));
    assert(!theme_bg_release_digest(&r, "removed"));
    assert(!theme_bg_release_verify(wire, n, argv[2], 1799999999, &r));
    assert(!theme_bg_release_verify(wire, n, argv[2], 1800086400, &r));
    wire[n - 2] ^= 1;
    assert(!theme_bg_release_verify(wire, n, argv[2], 1800000000, &r));
    assert(theme_bg_release_accept(123) && theme_bg_release_accept(123));
    assert(!theme_bg_release_accept(122));
    fail_commit = true;
    assert(!theme_bg_release_accept(124) && floor_version == 123);
    puts("theme_release: real ES256 verifier, expiry, signed object and rollback checks passed");
}
