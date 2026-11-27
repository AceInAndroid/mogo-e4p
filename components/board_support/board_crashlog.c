/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：崩溃日志的实现。RTC 内存跨软复位保留，所以这些行在崩溃重启后还在；
 * 冷启动（断电）时 magic 不匹配，视为空。
 *
 * English: Crash log implementation. RTC memory survives a soft reset, so the lines are still
 * there after a crash restart; on a cold boot the magic does not match and the log reads empty.
 */

#include "board_crashlog.h"

#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// 一行含时间戳（"12.345 "）与正文。40 字节装得下"connect/link up/subscribe"这类短标记。
// A line holds a timestamp ("12.345 ") and the text. Forty bytes fits short markers such as
// connect, link up and subscribe.
#define RP_CRASH_LOG_LEN 40
#define RP_CRASH_LOG_MAGIC 0x524C4F47u  // "RLOG"

RTC_NOINIT_ATTR static char s_lines[RP_CRASH_LOG_LINES][RP_CRASH_LOG_LEN];
RTC_NOINIT_ATTR static uint32_t s_written;
RTC_NOINIT_ATTR static uint32_t s_magic;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
// 首屏后停止开机标记，普通回首页不挤占诊断轨迹；无需额外 RTC 存储。
// Stop boot marks after the first frame so normal Home visits do not evict diagnostics; no extra RTC storage.
static bool s_boot_marks_done;

void rp_crash_log(const char *fmt, ...) {
    char line[RP_CRASH_LOG_LEN];
    const uint32_t ms = (uint32_t)(esp_timer_get_time() / 1000);
    int used = snprintf(line, sizeof(line), "%lu.%03lu ", (unsigned long)(ms / 1000),
                        (unsigned long)(ms % 1000));
    if (used < 0) used = 0;
    if ((size_t)used < sizeof(line)) {
        va_list args;
        va_start(args, fmt);
        vsnprintf(line + used, sizeof(line) - (size_t)used, fmt, args);
        va_end(args);
    }
    // 时间戳在 panic 之外的上下文里取；这里不做分配，也不碰文件系统。
    // The timestamp comes from outside the panic context; nothing here allocates or touches the FS.
    portENTER_CRITICAL(&s_lock);
    if (s_magic != RP_CRASH_LOG_MAGIC) {
        memset(s_lines, 0, sizeof(s_lines));
        s_written = 0;
        s_magic = RP_CRASH_LOG_MAGIC;
    }
    memcpy(s_lines[s_written % RP_CRASH_LOG_LINES], line, sizeof(s_lines[0]));
    ++s_written;
    portEXIT_CRITICAL(&s_lock);
}

uint8_t rp_crash_log_count(void) {
    if (s_magic != RP_CRASH_LOG_MAGIC || s_written == 0) return 0;
    return s_written < RP_CRASH_LOG_LINES ? (uint8_t)s_written : RP_CRASH_LOG_LINES;
}

const char *rp_crash_log_line(uint8_t index) {
    if (index >= rp_crash_log_count()) return NULL;
    return s_lines[(s_written - 1 - index) % RP_CRASH_LOG_LINES];
}

uint32_t rp_crash_log_serial(void) { return s_magic == RP_CRASH_LOG_MAGIC ? s_written : 0; }

void rp_crash_log_clear(void) {
    portENTER_CRITICAL(&s_lock);
    s_magic = 0;
    s_written = 0;
    portEXIT_CRITICAL(&s_lock);
}

void rp_boot_mark(const char *name) {
    if (s_boot_marks_done) return;
    rp_crash_log("boot %s %ums", name ? name : "?", (unsigned)(esp_timer_get_time() / 1000));
    if (name && strcmp(name, "frame") == 0) s_boot_marks_done = true;
}

/* ---- 跨复位黑匣子 / Cross-reset black-box ---- */

#define RP_BOOT_SEQ_MAGIC 0x52425351u   // "RBSQ"
#define RP_RESTART_MAGIC  0x52525354u   // "RRST"
#define RP_SLEEP_MAGIC    0x52534C50u   // "RSLP"

RTC_NOINIT_ATTR static uint32_t s_boot_seq;
RTC_NOINIT_ATTR static uint32_t s_boot_seq_magic;
RTC_NOINIT_ATTR static rp_restart_note_t s_restart_note;
RTC_NOINIT_ATTR static volatile rp_sleep_trace_t s_sleep_trace;
static rp_sleep_trace_t s_sleep_prev;
static bool s_sleep_prev_valid;
static int s_sleep_boot_reset;

uint32_t rp_boot_seq_next(void) {
    if (s_boot_seq_magic != RP_BOOT_SEQ_MAGIC) {
        s_boot_seq = 1;
        s_boot_seq_magic = RP_BOOT_SEQ_MAGIC;
    } else {
        ++s_boot_seq;
        if (s_boot_seq == 0) s_boot_seq = 1;
    }
    return s_boot_seq;
}

uint32_t rp_boot_seq(void) {
    return s_boot_seq_magic == RP_BOOT_SEQ_MAGIC ? s_boot_seq : 0;
}

void rp_restart_note_record(rp_restart_cause_t cause, uint32_t arg0, uint32_t arg1,
                            uint32_t arg2, uint32_t arg3, const char *detail) {
    if (cause == RP_RESTART_NONE) return;
    // 本次开机已记录过明确原因时保留首因，避免 shutdown hook 覆盖真实触发点。
    // Preserve the first explicit cause recorded during this boot so a generic shutdown hook cannot overwrite it.
    const uint32_t cur_seq = rp_boot_seq();
    if (s_restart_note.magic == RP_RESTART_MAGIC && s_restart_note.consumed == 0 &&
        s_restart_note.boot_seq == cur_seq && cur_seq != 0) {
        return;
    }
    s_restart_note.magic = 0;
    s_restart_note.boot_seq = cur_seq;
    s_restart_note.cause = (uint32_t)cause;
    s_restart_note.uptime_ms = (uint32_t)(esp_timer_get_time() / 1000);
    s_restart_note.arg0 = arg0;
    s_restart_note.arg1 = arg1;
    s_restart_note.arg2 = arg2;
    s_restart_note.arg3 = arg3;
    s_restart_note.consumed = 0;
    memset(s_restart_note.detail, 0, sizeof(s_restart_note.detail));
    if (detail != NULL) {
        size_t i = 0;
        for (; i + 1 < sizeof(s_restart_note.detail) && detail[i] != '\0'; ++i) {
            s_restart_note.detail[i] = detail[i];
        }
        s_restart_note.detail[i] = '\0';
    }
    s_restart_note.magic = RP_RESTART_MAGIC;
}

bool rp_restart_note_take(rp_restart_note_t *out) {
    if (s_restart_note.magic != RP_RESTART_MAGIC || s_restart_note.consumed != 0) return false;
    if (s_restart_note.cause == RP_RESTART_NONE || s_restart_note.cause > RP_RESTART_SHUTDOWN_HOOK) {
        s_restart_note.magic = 0;
        return false;
    }
    if (out != NULL) {
        *out = s_restart_note;
        out->detail[sizeof(out->detail) - 1] = '\0';
    }
    s_restart_note.consumed = 1;
    return true;
}

const char *rp_restart_cause_name(rp_restart_cause_t cause) {
    switch (cause) {
        case RP_RESTART_TPS_PGOOD: return "tps_pgood_timeout";
        case RP_RESTART_HOST_NORMAL: return "host_normal";
        case RP_RESTART_PMU_ACTION: return "pmu_action";
        case RP_RESTART_OTA: return "ota";
        case RP_RESTART_SHUTDOWN_HOOK: return "shutdown_hook";
        default: return "none";
    }
}

void rp_sleep_trace_boot(int reset_reason) {
    s_sleep_boot_reset = reset_reason;
    s_sleep_prev_valid = s_sleep_trace.magic == RP_SLEEP_MAGIC &&
        s_sleep_trace.phase >= RP_SLEEP_TRACE_PHASE_MIN &&
        s_sleep_trace.phase <= RP_SLEEP_TRACE_PHASE_MAX;
    if (s_sleep_prev_valid) {
        if (!s_sleep_trace.reset_reason) s_sleep_trace.reset_reason = (uint32_t)reset_reason;
        s_sleep_prev.magic = s_sleep_trace.magic;
        s_sleep_prev.phase = s_sleep_trace.phase;
        s_sleep_prev.sleeps = s_sleep_trace.sleeps;
        s_sleep_prev.ticks = s_sleep_trace.ticks;
        s_sleep_prev.sequence = s_sleep_trace.sequence;
        s_sleep_prev.reset_reason = s_sleep_trace.reset_reason;
        s_sleep_prev.detail = s_sleep_trace.detail;
    } else {
        memset(&s_sleep_prev, 0, sizeof(s_sleep_prev));
    }
}

void rp_sleep_trace_begin(void) {
    s_sleep_trace.magic = 0;
    s_sleep_trace.phase = RP_SLEEP_TRACE_PHASE_MIN;
    s_sleep_trace.sleeps = 0;
    s_sleep_trace.ticks = 0;
    s_sleep_trace.sequence = 0;
    s_sleep_trace.reset_reason = 0;
    s_sleep_trace.detail = 0;
    s_sleep_trace.magic = RP_SLEEP_MAGIC;
}

void IRAM_ATTR rp_sleep_trace_mark(uint32_t phase, int32_t detail) {
    // 仅写 RTC 整数，允许在关 Cache 的 PMU/MPLL 路径安全调用。
    // Write RTC integers only; safe on cache-disabled PMU/MPLL paths.
    if (s_sleep_trace.magic != RP_SLEEP_MAGIC) return;
    if (phase == RP_SLEEP_TRACE_PHASE_SLEEP_ENTER) ++s_sleep_trace.sleeps;
    if (phase == RP_SLEEP_TRACE_PHASE_CLOCK_SAMPLE) ++s_sleep_trace.ticks;
    s_sleep_trace.detail = detail;
    s_sleep_trace.phase = phase;
    ++s_sleep_trace.sequence;
}

bool rp_sleep_trace_previous(rp_sleep_trace_t *out, int *boot_reset) {
    if (boot_reset != NULL) *boot_reset = s_sleep_boot_reset;
    if (!s_sleep_prev_valid) return false;
    if (out != NULL) *out = s_sleep_prev;
    return true;
}
