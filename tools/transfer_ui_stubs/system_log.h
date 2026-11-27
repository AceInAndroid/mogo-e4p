#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool enabled;
    bool sd_ready;
    uint32_t current_bytes;
    uint32_t backup_bytes;
    uint32_t written_lines;
    uint32_t dropped_lines;
    uint32_t dropped_critical;
    uint32_t io_errors;
} system_log_status_t;

static inline void system_log_refresh_sizes(void) {}
static inline void system_log_get_status(system_log_status_t *out) {
    if (out) { *out = (system_log_status_t){0}; }
}
static inline bool system_log_flush(uint32_t timeout_ms) { (void)timeout_ms; return true; }
