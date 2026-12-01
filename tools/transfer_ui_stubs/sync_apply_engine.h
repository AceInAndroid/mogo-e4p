/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "transfer_ui_test_env.h"
typedef struct { int kind; } sync_envelope_t;
typedef struct { bool applied, ota_ready; char message[96]; } sync_apply_result_t;
typedef struct { int unused; } sync_apply_ops_t;
static inline bool sync_envelope_parse_json(const char *j, size_t n, sync_envelope_t *o) { (void)j; (void)n; (void)o; return false; }
static inline const char *sync_kind_name(int k) { (void)k; return "unknown"; }
static inline const sync_apply_ops_t *sync_apply_firmware_ops(void) { return NULL; }
static inline esp_err_t sync_apply_staged_file(const char *r, const sync_envelope_t *e, const char *s, const sync_apply_ops_t *o, sync_apply_result_t *res) {
    (void)r; (void)e; (void)s; (void)o; (void)res; return ESP_ERR_INVALID_ARG;
}
