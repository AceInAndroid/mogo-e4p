/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：崩溃现场的读取接口。记录由 panic 包装器写进 RTC，这里只负责读出来给屏显和串口。
 *
 * English: Reading side of the panic scene. The panic wrapper writes it into RTC; this only reads
 * it back for the screen and the log.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// 崩溃现场最多保存的栈字数（24 × 4 = 96 字节）。
/// Maximum 32-bit stack words retained from a panic frame (24 * 4 = 96 bytes).
#define CRASH_NOTE_STACK_MAX 24u

/// 增强版崩溃现场只读快照（跨软复位由 RTC 还原，供系统日志落盘与离线符号化）。
/// Read-only snapshot of the enhanced panic scene retained across soft reset in RTC.
typedef struct {
    uint32_t boot_seq;
    uint32_t uptime_ms;
    uint32_t core;
    uint32_t exception;
    uint32_t pseudo_excause;
    uint32_t mepc;
    uint32_t ra;
    uint32_t sp;
    uint32_t s0;
    uint32_t a0;
    uint32_t a1;
    uint32_t mcause;
    uint32_t mtval;
    uint32_t mstatus;
    uint32_t stack_count;
    uint32_t stack[CRASH_NOTE_STACK_MAX];
    char reason[32];
    char description[64];
    char abort_detail[64];
    char task_name[20];
    char page[24];
    char op[24];
} crash_note_report_t;

/// 是否有上一次崩溃的记录。/ Whether a crash from the previous run was recorded.
bool crash_note_valid(void);

/// 一行描述，形如 "panic pc=0x4201a2b4 exc=4 core=0 ..."；没有记录时返回 NULL。
/// 地址可以直接交给 addr2line 在固件 elf 上解析出函数与行号。
/// One-line description such as "panic pc=0x4201a2b4 exc=4 core=0 ..."; NULL without a record.
/// The address can go straight to addr2line against the firmware elf for a function and a line.
const char *crash_note_text(void);

/// 把记录打一遍（不清除）。启动时调用一次。/ Log the record once, without clearing it. Call at boot.
void crash_note_log(void);

/// 更新当前活动页面与操作上下文（仅写 DRAM 固定缓冲，供异常发生时直接带入崩溃现场）。
/// Update active page and operation context in fixed DRAM buffers for panic attribution.
void crash_note_set_context(const char *page, const char *op);

/// 消费一次尚未被系统日志转储的完整崩溃快照；已消费或无有效记录时返回 false。
/// Consume the unlogged detailed crash snapshot once; returns false when absent or already consumed.
bool crash_note_take_report(crash_note_report_t *out);

#ifdef __cplusplus
}
#endif
