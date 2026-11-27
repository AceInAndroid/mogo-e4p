/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：崩溃日志。最近若干条带时间戳的短文本留在 RTC 内存里，软复位不清它，
 * 于是崩溃后的第一次开机能把这些行原样列在屏幕上。这台设备没有随手可用的串口，
 * 崩溃前发生了什么只有这里说得清。面包屑只回答"最后一步是哪个事件"，这里回答"那之前都发生了什么"。
 *
 * English: Crash log. The last few timestamped short lines live in RTC memory, which a soft reset
 * leaves alone, so the first boot after a crash can list them on screen. This board has no
 * convenient console, and only this says what happened before a crash: the crumbs answer which
 * event came last, this answers what led up to it.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// 保留的行数。/ Number of lines kept.
#define RP_CRASH_LOG_LINES 24

/// 写一条日志（自动加时间戳前缀）。会挤掉最旧的一条。
/// Write one line, with a timestamp prefix added. The oldest line is pushed out.
void rp_crash_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/// 可读的行数（最多 RP_CRASH_LOG_LINES）。/ Lines available, at most RP_CRASH_LOG_LINES.
uint8_t rp_crash_log_count(void);

/// 第 index 行（0 是最新），越界返回 NULL。/ Line `index`, 0 being the newest; NULL when out of range.
const char *rp_crash_log_line(uint8_t index);

/// 总行数，单调递增：界面靠它判断有没有新的一行。/ Total lines written; the UI uses it to spot new ones.
uint32_t rp_crash_log_serial(void);

/// 清空（用户看过之后）。/ Clear, once the user has seen it.
void rp_crash_log_clear(void);

/// 记一条开机分段计时，形如 "boot splash 1234ms"（毫秒为开机以来的时间）。
/// 首帧标记之后忽略调用，普通回首页不会挤掉开机诊断。/ Ignore calls after the first frame; normal Home visits do not evict boot diagnostics.
/// 这台设备没有随身串口，开机慢在哪一段只能靠这几行说清楚。
/// Record one boot-phase mark, such as "boot splash 1234ms" (milliseconds since power-on). This
/// board has no console at hand, and these lines are how a slow boot says which phase it was in.
void rp_boot_mark(const char *name);

/* ---- 跨复位黑匣子（开机序号、受控重启原因、浅睡阶段） / Cross-reset black-box ---- */

/// 递增并返回本次开机代次（跨软复位连续，冷启归 1）。
/// Increment and return the monotonic boot sequence across soft resets (1 on cold boot).
uint32_t rp_boot_seq_next(void);
/// 返回当前开机代次（调用 rp_boot_seq_next 后非零）。/ Return the current boot sequence.
uint32_t rp_boot_seq(void);

/// 受控或板级强制重启的原因编号，写入 RTC 供下次开机还原。
/// Cause code for controlled or board-forced restarts, retained in RTC for the next boot.
typedef enum {
    RP_RESTART_NONE = 0,          ///< 无记录 / None
    RP_RESTART_TPS_PGOOD = 1,     ///< TPS65185 上电 4 次超时 / TPS65185 PWR_GOOD timeout
    RP_RESTART_HOST_NORMAL = 2,   ///< 主动重启 / Explicit host restart
    RP_RESTART_PMU_ACTION = 3,    ///< 电源动作重启 / PMU restart action
    RP_RESTART_OTA = 4,           ///< OTA 升级后重启 / Post-OTA reboot
    RP_RESTART_SHUTDOWN_HOOK = 5, ///< IDF 关闭钩子兜底 / IDF shutdown fallback
} rp_restart_cause_t;

typedef struct {
    uint32_t magic;
    uint32_t boot_seq;
    uint32_t cause;
    uint32_t uptime_ms;
    uint32_t arg0;
    uint32_t arg1;
    uint32_t arg2;
    uint32_t arg3;
    uint32_t consumed;
    char detail[48];
} rp_restart_note_t;

/// 重启前在 RTC 记录原因与最多四个状态参数；重复调用默认保留首条有效原因。
/// Record a restart reason and up to four status words in RTC before esp_restart(); keep the first cause.
void rp_restart_note_record(rp_restart_cause_t cause, uint32_t arg0, uint32_t arg1,
                            uint32_t arg2, uint32_t arg3, const char *detail);
/// 消费上一次开机留下的重启原因（仅首次返回 true）。/ Consume the previous boot's restart note once.
bool rp_restart_note_take(rp_restart_note_t *out);
/// 将原因码转为可读短名。/ Convert a restart cause code to a short readable name.
const char *rp_restart_cause_name(rp_restart_cause_t cause);

/// 轻量常驻浅睡阶段轨迹（兼容 lock_sleep_phase_t 编号 1..17）。
/// Always-on lightweight light-sleep stage breadcrumb in RTC (phase IDs 1..17).
#define RP_SLEEP_TRACE_PHASE_MIN 1u
#define RP_SLEEP_TRACE_PHASE_MAX 17u
#define RP_SLEEP_TRACE_PHASE_SLEEP_ENTER 3u
#define RP_SLEEP_TRACE_PHASE_CLOCK_SAMPLE 6u
#define RP_SLEEP_PHASE_ADMISSION 1u
#define RP_SLEEP_PHASE_PARKED 2u
#define RP_SLEEP_PHASE_SLEEP_ENTER 3u
#define RP_SLEEP_PHASE_SLEEP_RETURN 4u
#define RP_SLEEP_PHASE_CACHE_RESTORED 5u
#define RP_SLEEP_PHASE_CLOCK_SAMPLE 6u
#define RP_SLEEP_PHASE_EXIT 13u
#define RP_SLEEP_PHASE_PMU_ENTER 14u
#define RP_SLEEP_PHASE_MPLL_ENTER 15u
#define RP_SLEEP_PHASE_MPLL_RETURN 16u
#define RP_SLEEP_PHASE_PMU_RETURN 17u

typedef struct {
    uint32_t magic;
    uint32_t phase;
    uint32_t sleeps;
    uint32_t ticks;
    uint32_t sequence;
    uint32_t reset_reason;
    int32_t detail;
} rp_sleep_trace_t;

/// 开机早期调用一次：快照上轮锁屏浅睡轨迹并在二次 USB 复位时保留首次复位原因。
/// Call once early at boot to snapshot the prior lock/sleep trace while preserving the first reset reason.
void rp_sleep_trace_boot(int reset_reason);
/// 每次进入锁屏浅睡前重置本轮轨迹。/ Reset the trace before each locked light-sleep session.
void rp_sleep_trace_begin(void);
/// IRAM 安全阶段打点（仅写 RTC 整数，不访问 Cache/锁/日志）。
/// IRAM-safe phase marker using RTC integer stores only (no cache, locks or logging).
void rp_sleep_trace_mark(uint32_t phase, int32_t detail);
/// 读取开机时捕获的上轮浅睡轨迹；无有效记录返回 false。/ Read the previous boot's captured sleep trace.
bool rp_sleep_trace_previous(rp_sleep_trace_t *out, int *boot_reset);

#ifdef __cplusplus
}
#endif
