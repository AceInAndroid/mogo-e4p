/*
 * SPDX-FileCopyrightText: 2026 mogo-e4p contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：统一同步信封解析、流式 SHA-256 校验、原子落盘与 USB-C 离线清单应用。
 * English: Unified sync envelope parsing, streaming SHA-256 verification, atomic staging and USB-C offline inbox apply.
 */
#include "sync_apply_engine.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cJSON.h"
#include "psa/crypto.h"

#ifndef SYNC_APPLY_HOST_TEST
#include "../ota/ota_update.h"
#include "../settings/settings.h"
#include "shutdown_wallpaper.h"
#endif

static bool is_hex_64(const char *s) {
    if (!s) return false;
    for (size_t i = 0; i < 64u; ++i) {
        if (!isxdigit((unsigned char)s[i])) return false;
    }
    return s[64] == '\0';
}

static bool has_ext(const char *name, const char *ext) {
    size_t n = strlen(name), e = strlen(ext);
    return n > e && strcasecmp(name + n - e, ext) == 0;
}

static bool valid_filename_for_kind(sync_kind_t kind, const char *name) {
    if (!name || !name[0] || name[0] == '.') return false;
    size_t len = strlen(name);
    if (len >= 120u) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20u || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            return false;
        }
    }
    if (strstr(name, "..") != NULL) return false;
    if (kind == SYNC_KIND_OTA_FIRMWARE) return has_ext(name, ".bin");
    return has_ext(name, ".jpg") || has_ext(name, ".jpeg") || has_ext(name, ".png");
}

static sync_kind_t parse_kind(const char *s) {
    if (!s) return SYNC_KIND_UNKNOWN;
    if (strcmp(s, "standby_wallpaper") == 0) return SYNC_KIND_STANDBY_WALLPAPER;
    if (strcmp(s, "shutdown_wallpaper") == 0) return SYNC_KIND_SHUTDOWN_WALLPAPER;
    if (strcmp(s, "lock_cover") == 0) return SYNC_KIND_LOCK_COVER;
    if (strcmp(s, "reader_bg") == 0) return SYNC_KIND_READER_BG;
    if (strcmp(s, "ota_firmware") == 0) return SYNC_KIND_OTA_FIRMWARE;
    return SYNC_KIND_UNKNOWN;
}

const char *sync_kind_name(sync_kind_t kind) {
    switch (kind) {
        case SYNC_KIND_STANDBY_WALLPAPER: return "standby_wallpaper";
        case SYNC_KIND_SHUTDOWN_WALLPAPER: return "shutdown_wallpaper";
        case SYNC_KIND_LOCK_COVER: return "lock_cover";
        case SYNC_KIND_READER_BG: return "reader_bg";
        case SYNC_KIND_OTA_FIRMWARE: return "ota_firmware";
        default: return "unknown";
    }
}

static bool copy_str(const char *src, char *dst, size_t cap) {
    if (!src || !dst || !cap) return false;
    size_t len = strlen(src);
    if (len >= cap) return false;
    memcpy(dst, src, len + 1u);
    return true;
}

static bool parse_envelope_object(const cJSON *obj, sync_envelope_t *out) {
    if (!cJSON_IsObject(obj) || !out) return false;
    memset(out, 0, sizeof(*out));
    out->apply_immediately = true;
    out->fit_crop = true;
    out->show_shutdown_hint = true;

    const cJSON *j_kind = cJSON_GetObjectItemCaseSensitive(obj, "kind");
    const cJSON *j_name = cJSON_GetObjectItemCaseSensitive(obj, "filename");
    const cJSON *j_sha = cJSON_GetObjectItemCaseSensitive(obj, "sha256");
    const cJSON *j_size = cJSON_GetObjectItemCaseSensitive(obj, "size");
    if (!cJSON_IsString(j_kind) || !cJSON_IsString(j_name) || !cJSON_IsString(j_sha) || !cJSON_IsNumber(j_size)) {
        return false;
    }

    out->kind = parse_kind(j_kind->valuestring);
    if (out->kind == SYNC_KIND_UNKNOWN) return false;
    if (!valid_filename_for_kind(out->kind, j_name->valuestring)) return false;
    if (!is_hex_64(j_sha->valuestring)) return false;
    if (j_size->valuedouble <= 0.0) return false;
    uint64_t size = (uint64_t)j_size->valuedouble;
    uint64_t limit = out->kind == SYNC_KIND_OTA_FIRMWARE ? SYNC_OTA_MAX_BYTES : SYNC_IMAGE_MAX_BYTES;
    if (size > limit) return false;

    out->size = size;
    if (!copy_str(j_name->valuestring, out->filename, sizeof(out->filename))) return false;
    for (size_t i = 0; i < 64u; ++i) out->sha256[i] = (char)tolower((unsigned char)j_sha->valuestring[i]);
    out->sha256[64] = '\0';

    const cJSON *j_tid = cJSON_GetObjectItemCaseSensitive(obj, "task_id");
    if (cJSON_IsString(j_tid) && j_tid->valuestring[0]) {
        if (!copy_str(j_tid->valuestring, out->task_id, sizeof(out->task_id))) return false;
    }
    const cJSON *j_apply = cJSON_GetObjectItemCaseSensitive(obj, "apply_immediately");
    if (cJSON_IsBool(j_apply)) out->apply_immediately = cJSON_IsTrue(j_apply);

    // 透明书封默认完整显示，壁纸默认裁剪填满。/ Transparent covers default to contain; wallpapers default to crop fill.
    out->fit_crop = (out->kind != SYNC_KIND_LOCK_COVER);

    const cJSON *params = cJSON_GetObjectItemCaseSensitive(obj, "params");
    if (cJSON_IsObject(params)) {
        const cJSON *j_fit = cJSON_GetObjectItemCaseSensitive(params, "fit_mode");
        if (cJSON_IsString(j_fit)) {
            if (strcmp(j_fit->valuestring, "contain") == 0) out->fit_crop = false;
            else if (strcmp(j_fit->valuestring, "crop_fill") == 0) out->fit_crop = true;
        }
        const cJSON *j_hint = cJSON_GetObjectItemCaseSensitive(params, "show_shutdown_hint");
        if (cJSON_IsBool(j_hint)) out->show_shutdown_hint = cJSON_IsTrue(j_hint);
        const cJSON *j_ver = cJSON_GetObjectItemCaseSensitive(params, "target_version");
        if (cJSON_IsString(j_ver) && j_ver->valuestring[0]) {
            (void)copy_str(j_ver->valuestring, out->target_version, sizeof(out->target_version));
        }
    }
    return true;
}

bool sync_envelope_parse_json(const char *json, size_t length, sync_envelope_t *out) {
    if (!json || !length || length > SYNC_ENVELOPE_MAX_BYTES || !out) return false;
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(json, length, &end, false);
    if (!root) return false;
    bool ok = parse_envelope_object(root, out);
    cJSON_Delete(root);
    return ok;
}

bool sync_target_path(const char *root_dir, const sync_envelope_t *item, char *out, size_t cap) {
    if (!root_dir || !root_dir[0] || !item || !out || !cap) return false;
    int n = -1;
    switch (item->kind) {
        case SYNC_KIND_STANDBY_WALLPAPER:
        case SYNC_KIND_SHUTDOWN_WALLPAPER:
            n = snprintf(out, cap, "%s/pictures/sync_wp_%s", root_dir, item->filename);
            break;
        case SYNC_KIND_LOCK_COVER:
            n = snprintf(out, cap, "%s/pictures/sync_cov_%s", root_dir, item->filename);
            break;
        case SYNC_KIND_READER_BG:
            n = snprintf(out, cap, "%s/pictures/sync_bg_%s", root_dir, item->filename);
            break;
        case SYNC_KIND_OTA_FIRMWARE:
            n = snprintf(out, cap, "%s/update/mogo-update.bin", root_dir);
            break;
        default:
            return false;
    }
    return n > 0 && (size_t)n < cap;
}

static bool ensure_parent_dir(const char *path) {
    char buf[288];
    if (!copy_str(path, buf, sizeof(buf))) return false;
    char *slash = strrchr(buf, '/');
    if (!slash || slash == buf) return true;
    *slash = '\0';
    for (char *p = buf + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(buf, 0755) != 0 && errno != EEXIST) return false;
            *p = '/';
        }
    }
    return mkdir(buf, 0755) == 0 || errno == EEXIST;
}

esp_err_t sync_verify_file_sha256(const char *path, const char *expected_hex, uint64_t expected_size) {
    if (!path || !is_hex_64(expected_hex) || !expected_size) return ESP_ERR_INVALID_ARG;
    struct stat st = {0};
    if (stat(path, &st) != 0) return ESP_ERR_NOT_FOUND;
    if (st.st_size < 0 || (uint64_t)st.st_size != expected_size) return ESP_ERR_INVALID_SIZE;

    FILE *fp = fopen(path, "rb");
    if (!fp) return ESP_ERR_NOT_FOUND;

    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    if (psa_crypto_init() != PSA_SUCCESS || psa_hash_setup(&op, PSA_ALG_SHA_256) != PSA_SUCCESS) {
        fclose(fp);
        return ESP_FAIL;
    }

    uint8_t chunk[2048];
    uint64_t total = 0;
    esp_err_t err = ESP_OK;
    while (true) {
        size_t n = fread(chunk, 1, sizeof(chunk), fp);
        if (n > 0) {
            total += n;
            if (psa_hash_update(&op, chunk, n) != PSA_SUCCESS) {
                err = ESP_FAIL;
                break;
            }
        }
        if (n < sizeof(chunk)) {
            if (ferror(fp)) err = ESP_FAIL;
            break;
        }
    }
    fclose(fp);

    if (err != ESP_OK || total != expected_size) {
        psa_hash_abort(&op);
        return err != ESP_OK ? err : ESP_ERR_INVALID_SIZE;
    }

    uint8_t digest[32];
    size_t digest_len = 0;
    if (psa_hash_finish(&op, digest, sizeof(digest), &digest_len) != PSA_SUCCESS || digest_len != 32u) {
        psa_hash_abort(&op);
        return ESP_FAIL;
    }

    static const char hex[] = "0123456789abcdef";
    char actual[65];
    for (size_t i = 0; i < 32u; ++i) {
        actual[i * 2u] = hex[(digest[i] >> 4) & 0x0Fu];
        actual[i * 2u + 1u] = hex[digest[i] & 0x0Fu];
    }
    actual[64] = '\0';
    return strcasecmp(actual, expected_hex) == 0 ? ESP_OK : ESP_ERR_INVALID_CRC;
}

static esp_err_t move_file_atomic(const char *src, const char *dst) {
    if (strcmp(src, dst) == 0) return ESP_OK;
    if (!ensure_parent_dir(dst)) return ESP_FAIL;
    (void)unlink(dst);
    if (rename(src, dst) == 0) return ESP_OK;

    // 跨目录/卷回退复制后删源。/ Fallback to copy-and-unlink if rename fails across directories.
    FILE *in = fopen(src, "rb");
    if (!in) return ESP_ERR_NOT_FOUND;
    FILE *out = fopen(dst, "wb");
    if (!out) { fclose(in); return ESP_FAIL; }
    uint8_t buf[2048];
    esp_err_t err = ESP_OK;
    while (true) {
        size_t n = fread(buf, 1, sizeof(buf), in);
        if (n > 0 && fwrite(buf, 1, n, out) != n) { err = ESP_FAIL; break; }
        if (n < sizeof(buf)) { if (ferror(in)) err = ESP_FAIL; break; }
    }
    fflush(out);
    int fd = fileno(out);
    if (fd >= 0) (void)fsync(fd);
    fclose(out);
    fclose(in);
    if (err != ESP_OK) {
        (void)unlink(dst);
        return err;
    }
    (void)unlink(src);
    return ESP_OK;
}

esp_err_t sync_apply_staged_file(const char *root_dir, const sync_envelope_t *item, const char *staged_path,
                                 const sync_apply_ops_t *ops, sync_apply_result_t *result) {
    sync_apply_result_t local = {0};
    if (!root_dir || !item || !staged_path) {
        local.error = ESP_ERR_INVALID_ARG;
        if (result) *result = local;
        return local.error;
    }

    if (!sync_target_path(root_dir, item, local.target_path, sizeof(local.target_path))) {
        local.error = ESP_ERR_INVALID_ARG;
        snprintf(local.message, sizeof(local.message), "invalid target path");
        if (result) *result = local;
        return local.error;
    }

    local.error = sync_verify_file_sha256(staged_path, item->sha256, item->size);
    if (local.error != ESP_OK) {
        snprintf(local.message, sizeof(local.message), "sha256 or size mismatch");
        if (result) *result = local;
        return local.error;
    }

    local.error = move_file_atomic(staged_path, local.target_path);
    if (local.error != ESP_OK) {
        snprintf(local.message, sizeof(local.message), "file commit failed");
        if (result) *result = local;
        return local.error;
    }

    if (item->apply_immediately && ops) {
        bool ok = false;
        switch (item->kind) {
            case SYNC_KIND_STANDBY_WALLPAPER:
                ok = ops->apply_standby_wallpaper && ops->apply_standby_wallpaper(local.target_path, item->fit_crop);
                break;
            case SYNC_KIND_SHUTDOWN_WALLPAPER:
                ok = ops->apply_shutdown_wallpaper &&
                     ops->apply_shutdown_wallpaper(local.target_path, item->fit_crop, item->show_shutdown_hint);
                break;
            case SYNC_KIND_LOCK_COVER:
                ok = ops->apply_lock_cover && ops->apply_lock_cover(local.target_path, item->fit_crop);
                break;
            case SYNC_KIND_READER_BG:
                ok = ops->apply_reader_bg && ops->apply_reader_bg(local.target_path);
                break;
            case SYNC_KIND_OTA_FIRMWARE: {
                char ver[33] = {0};
                ok = ops->stage_ota_firmware &&
                     ops->stage_ota_firmware(local.target_path, ver, sizeof(ver), local.message, sizeof(local.message));
                local.ota_ready = ok;
                break;
            }
            default:
                ok = false;
                break;
        }
        local.applied = ok;
        if (!ok) {
            local.error = ESP_FAIL;
            if (!local.message[0]) snprintf(local.message, sizeof(local.message), "apply setting failed");
        }
    }

    if (result) *result = local;
    return local.error;
}

esp_err_t sync_inbox_process(const char *root_dir, const sync_apply_ops_t *ops, sync_inbox_summary_t *summary) {
    sync_inbox_summary_t local = {0};
    if (!root_dir || !root_dir[0]) return ESP_ERR_INVALID_ARG;

    char inbox_path[288];
    int n = snprintf(inbox_path, sizeof(inbox_path), "%s/.readpico/sync/inbox.json", root_dir);
    if (n <= 0 || (size_t)n >= sizeof(inbox_path)) return ESP_ERR_INVALID_ARG;

    struct stat st = {0};
    if (stat(inbox_path, &st) != 0) {
        if (summary) *summary = local;
        return ESP_ERR_NOT_FOUND;
    }
    if (st.st_size <= 0 || (size_t)st.st_size > SYNC_INBOX_MAX_BYTES) {
        (void)unlink(inbox_path);
        if (summary) *summary = local;
        return ESP_ERR_INVALID_SIZE;
    }

    size_t len = (size_t)st.st_size;
    char *raw = malloc(len + 1u);
    if (!raw) return ESP_ERR_NO_MEM;

    FILE *fp = fopen(inbox_path, "rb");
    if (!fp) { free(raw); return ESP_ERR_NOT_FOUND; }
    size_t got = fread(raw, 1, len, fp);
    fclose(fp);
    raw[got] = '\0';

    cJSON *root = cJSON_ParseWithLength(raw, got);
    free(raw);
    if (!root) {
        (void)unlink(inbox_path);
        if (summary) *summary = local;
        return ESP_ERR_INVALID_ARG;
    }

    const cJSON *items = cJSON_IsArray(root) ? root : cJSON_GetObjectItemCaseSensitive(root, "items");
    if (!cJSON_IsArray(items)) {
        cJSON_Delete(root);
        (void)unlink(inbox_path);
        if (summary) *summary = local;
        return ESP_ERR_INVALID_ARG;
    }

    int count = cJSON_GetArraySize(items);
    if (count > (int)SYNC_INBOX_MAX_ITEMS) count = (int)SYNC_INBOX_MAX_ITEMS;
    for (int i = 0; i < count; ++i) {
        const cJSON *entry = cJSON_GetArrayItem(items, i);
        sync_envelope_t env = {0};
        local.total++;
        if (!parse_envelope_object(entry, &env)) {
            local.failed++;
            continue;
        }
        char staged[288];
        int sn = snprintf(staged, sizeof(staged), "%s/.readpico/sync/%s", root_dir, env.filename);
        if (sn <= 0 || (size_t)sn >= sizeof(staged)) {
            local.failed++;
            continue;
        }
        sync_apply_result_t res = {0};
        if (sync_apply_staged_file(root_dir, &env, staged, ops, &res) == ESP_OK) {
            local.succeeded++;
            if (res.ota_ready) {
                local.ota_ready = true;
                (void)copy_str(env.target_version, local.ota_version, sizeof(local.ota_version));
            }
        } else {
            local.failed++;
        }
    }

    cJSON_Delete(root);
    // 无论部分成功或失败都移除旧清单，避免每次插拔卡重复重放。/ Always remove consumed inbox to avoid replay on next remount.
    (void)unlink(inbox_path);
    if (summary) *summary = local;
    return ESP_OK;
}

#ifndef SYNC_APPLY_HOST_TEST
static bool fw_apply_standby_wallpaper(const char *path, bool fit_crop) {
    app_settings_set_wallpaper_path(path);
    if (!app_settings_set_wallpaper_mode(fit_crop ? APP_WALLPAPER_MODE_CROP : APP_WALLPAPER_MODE_FIT)) return false;
    app_settings_set_lock_style(1);
    return true;
}

static bool fw_apply_shutdown_wallpaper(const char *path, bool fit_crop, bool show_hint) {
    app_shutdown_wallpaper_t val = *app_settings_shutdown_wallpaper();
    if (!copy_str(path, val.path, sizeof(val.path))) return false;
    val.style = APP_OFF_CUSTOM;
    val.fit = fit_crop ? 0u : 1u;
    val.show_hint = show_hint ? 1u : 0u;
    shutdown_wallpaper_request(&val, true);
    return app_settings_set_shutdown_wallpaper(&val);
}

static bool fw_apply_lock_cover(const char *path, bool fit_crop) {
    app_settings_set_bookmark_path(path);
    if (!app_settings_set_bookmark_mode(fit_crop ? APP_BOOKMARK_MODE_CROP : APP_BOOKMARK_MODE_FIT)) return false;
    app_settings_set_lock_style(3);
    return true;
}

static bool fw_apply_reader_bg(const char *path) {
    return app_settings_set_book_background_path(path);
}

static bool fw_stage_ota_firmware(const char *path, char *out_version, size_t version_cap, char *out_msg, size_t msg_cap) {
    pico_ota_info_t info = {0};
    esp_err_t err = pico_ota_inspect(path, &info);
    if (out_version && version_cap) snprintf(out_version, version_cap, "%s", info.candidate_version);
    if (out_msg && msg_cap) snprintf(out_msg, msg_cap, "%s", info.message);
    return err == ESP_OK && info.ready;
}

static const sync_apply_ops_t s_firmware_ops = {
    .apply_standby_wallpaper = fw_apply_standby_wallpaper,
    .apply_shutdown_wallpaper = fw_apply_shutdown_wallpaper,
    .apply_lock_cover = fw_apply_lock_cover,
    .apply_reader_bg = fw_apply_reader_bg,
    .stage_ota_firmware = fw_stage_ota_firmware,
};

const sync_apply_ops_t *sync_apply_firmware_ops(void) { return &s_firmware_ops; }
#else
const sync_apply_ops_t *sync_apply_firmware_ops(void) { return NULL; }
#endif
