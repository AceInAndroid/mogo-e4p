/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：崩溃现场。panic 时把异常类型、触发地址与描述写进 RTC 内存，下一次开机由首页显示
 * 并由串口打一遍。这台设备没有随手可用的串口，崩溃原因没有别的地方可以留。
 * 写记录只用整数赋值：panic 上下文里不能指望 printf 或分配。
 *
 * English: The panic scene. On a panic the exception type, faulting address and description go
 * into RTC memory, and the next boot shows them on the home screen and logs them once. This board
 * has no convenient console, and a crash has nowhere else to be remembered. Only integer
 * assignments happen here: the panic context cannot rely on printf or allocation.
 */

#include "crash_note.h"

#include <stdio.h>
#include <string.h>

#include "board_crashlog.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_private/panic_internal.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#if defined(CONFIG_IDF_TARGET_ARCH_RISCV)
#include "riscv/rvruntime-frames.h"
#endif

static const char *TAG = "crash";

// RTC 内存跨软复位保留，所以崩溃后的第一次开机读到的就是上一次的现场。
// RTC memory survives a soft reset, so the first boot after a crash reads the previous scene.
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t boot_seq;
    uint32_t consumed;
    uint32_t uptime_ms;
    uint32_t addr;         // 触发异常的指令地址 / instruction address that faulted
    uint32_t reason_ptr;   // 原因字符串指针（可能在 flash） / reason string pointer (may be in flash)
    uint32_t desc_ptr;     // 描述字符串指针（可能在 flash） / description string pointer (may be in flash)
    uint32_t exception;
    uint32_t core;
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
    char reason_dram[32];
    char desc_dram[64];
    char abort_dram[64];
    char task_name[20];
    char page[24];
    char op[24];
} crash_note_t;

#define CRASH_NOTE_MAGIC 0x434E4F55u  // "CNOU" v2
#define CRASH_NOTE_VERSION 2u
RTC_NOINIT_ATTR static crash_note_t s_note;
static DRAM_ATTR char s_ctx_page[24];
static DRAM_ATTR char s_ctx_op[24];

static void IRAM_ATTR copy_dram_cstr(char *dst, size_t cap, const char *src) {
    if (cap == 0) return;
    dst[0] = '\0';
    if (src == NULL || !esp_ptr_in_dram(src)) return;
    size_t i = 0;
    for (; i + 1 < cap; ++i) {
        const char *p = src + i;
        if (!esp_ptr_in_dram(p)) break;
        const char c = *p;
        if (c == '\0') break;
        dst[i] = (c >= 0x20 && c < 0x7f) ? c : ' ';
    }
    dst[i] = '\0';
}

static void copy_ro_or_dram(char *dst, size_t cap, const char *dram_copy, uint32_t raw_ptr) {
    if (cap == 0) return;
    dst[0] = '\0';
    if (dram_copy != NULL && dram_copy[0] != '\0') {
        snprintf(dst, cap, "%s", dram_copy);
        return;
    }
    const char *p = (const char *)(uintptr_t)raw_ptr;
    if (p == NULL || (!esp_ptr_in_drom(p) && !esp_ptr_in_dram(p) && !esp_ptr_in_rom(p))) return;
    size_t i = 0;
    for (; i + 1 < cap && p[i] != '\0'; ++i) {
        const char c = p[i];
        dst[i] = (c >= 0x20 && c < 0x7f) ? c : ' ';
    }
    dst[i] = '\0';
}

void crash_note_set_context(const char *page, const char *op) {
    if (page != NULL) {
        size_t i = 0;
        for (; i + 1 < sizeof(s_ctx_page) && page[i] != '\0'; ++i) s_ctx_page[i] = page[i];
        s_ctx_page[i] = '\0';
    }
    if (op != NULL) {
        size_t i = 0;
        for (; i + 1 < sizeof(s_ctx_op) && op[i] != '\0'; ++i) s_ctx_op[i] = op[i];
        s_ctx_op[i] = '\0';
    }
}

// 链接器由 --wrap 提供：指向被包住的那个原始实现。
// Provided by the linker through --wrap: the original implementation being wrapped.
void __real_esp_panic_handler(panic_info_t *info);

// 包住 IDF 的 panic 处理器：先记现场，再交给原来的实现去打印与重启。
// 仅访问 DRAM 与 RTC 内存，绝不解引用 Flash 或调用 printf/malloc。
// Wraps the IDF panic handler: record the scene in RTC using DRAM/RTC accesses only, then let
// the original handler print and restart.
void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t *info) {
    if (info != NULL) {
        s_note.magic = 0;
        s_note.version = CRASH_NOTE_VERSION;
        s_note.boot_seq = rp_boot_seq();
        s_note.consumed = 0;
        s_note.uptime_ms = (uint32_t)(esp_timer_get_time() / 1000);
        s_note.addr = (uint32_t)(uintptr_t)info->addr;
        s_note.reason_ptr = (uint32_t)(uintptr_t)info->reason;
        s_note.desc_ptr = (uint32_t)(uintptr_t)info->description;
        s_note.exception = (uint32_t)info->exception;
        s_note.core = (uint32_t)info->core;
        s_note.pseudo_excause = info->pseudo_excause ? 1u : 0u;
        s_note.mepc = s_note.addr;
        s_note.ra = s_note.sp = s_note.s0 = s_note.a0 = s_note.a1 = 0;
        s_note.mcause = s_note.mtval = s_note.mstatus = 0;
        s_note.stack_count = 0;

        copy_dram_cstr(s_note.reason_dram, sizeof(s_note.reason_dram), info->reason);
        copy_dram_cstr(s_note.desc_dram, sizeof(s_note.desc_dram), info->description);
        copy_dram_cstr(s_note.abort_dram, sizeof(s_note.abort_dram),
                       g_panic_abort ? g_panic_abort_details : NULL);
        copy_dram_cstr(s_note.page, sizeof(s_note.page), s_ctx_page);
        copy_dram_cstr(s_note.op, sizeof(s_note.op), s_ctx_op);
        s_note.task_name[0] = '\0';
        if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) {
            TaskHandle_t cur = xTaskGetCurrentTaskHandle();
            if (cur != NULL && esp_ptr_in_dram(cur)) {
                copy_dram_cstr(s_note.task_name, sizeof(s_note.task_name), pcTaskGetName(cur));
            }
        }

#if defined(CONFIG_IDF_TARGET_ARCH_RISCV)
        if (info->frame != NULL && esp_ptr_in_dram(info->frame) &&
            esp_ptr_in_dram((const uint8_t *)info->frame + sizeof(RvExcFrame) - 1)) {
            const RvExcFrame *f = (const RvExcFrame *)info->frame;
            s_note.mepc = (uint32_t)f->mepc;
            s_note.ra = (uint32_t)f->ra;
            s_note.sp = (uint32_t)f->sp;
            s_note.s0 = (uint32_t)f->s0;
            s_note.a0 = (uint32_t)f->a0;
            s_note.a1 = (uint32_t)f->a1;
            s_note.mcause = (uint32_t)f->mcause;
            s_note.mtval = (uint32_t)f->mtval;
            s_note.mstatus = (uint32_t)f->mstatus;
            const uint32_t sp = s_note.sp & ~3u;
            if (sp != 0 && esp_ptr_in_dram((const void *)(uintptr_t)sp)) {
                uint32_t n = 0;
                for (; n < CRASH_NOTE_STACK_MAX; ++n) {
                    const uintptr_t word_addr = (uintptr_t)sp + (uintptr_t)n * 4u;
                    if (!esp_ptr_in_dram((const void *)word_addr) ||
                        !esp_ptr_in_dram((const void *)(word_addr + 3u))) {
                        break;
                    }
                    s_note.stack[n] = *(const uint32_t *)word_addr;
                }
                s_note.stack_count = n;
            }
        }
#endif
        // magic 最后写：它落地才算这条记录完整。
        // The magic goes last: only once it lands is the record complete.
        s_note.magic = CRASH_NOTE_MAGIC;
    }
    __real_esp_panic_handler(info);
}

bool crash_note_valid(void) {
    return s_note.magic == CRASH_NOTE_MAGIC && s_note.version == CRASH_NOTE_VERSION;
}

const char *crash_note_text(void) {
    static char line[160];
    if (!crash_note_valid()) return NULL;
    char desc[64];
    copy_ro_or_dram(desc, sizeof(desc), s_note.desc_dram, s_note.desc_ptr);
    snprintf(line, sizeof(line), "panic pc=0x%08lx ra=0x%08lx exc=%lu core=%lu task=%s %s",
             (unsigned long)s_note.mepc, (unsigned long)s_note.ra,
             (unsigned long)s_note.exception, (unsigned long)s_note.core,
             s_note.task_name[0] ? s_note.task_name : "?", desc);
    return line;
}

void crash_note_log(void) {
    const char *line = crash_note_text();
    if (line != NULL) ESP_LOGE(TAG, "%s", line);
}

bool crash_note_take_report(crash_note_report_t *out) {
    if (!crash_note_valid() || s_note.consumed != 0) return false;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->boot_seq = s_note.boot_seq;
        out->uptime_ms = s_note.uptime_ms;
        out->core = s_note.core;
        out->exception = s_note.exception;
        out->pseudo_excause = s_note.pseudo_excause;
        out->mepc = s_note.mepc;
        out->ra = s_note.ra;
        out->sp = s_note.sp;
        out->s0 = s_note.s0;
        out->a0 = s_note.a0;
        out->a1 = s_note.a1;
        out->mcause = s_note.mcause;
        out->mtval = s_note.mtval;
        out->mstatus = s_note.mstatus;
        out->stack_count = s_note.stack_count > CRASH_NOTE_STACK_MAX
            ? CRASH_NOTE_STACK_MAX : s_note.stack_count;
        for (uint32_t i = 0; i < out->stack_count; ++i) out->stack[i] = s_note.stack[i];
        copy_ro_or_dram(out->reason, sizeof(out->reason), s_note.reason_dram, s_note.reason_ptr);
        copy_ro_or_dram(out->description, sizeof(out->description), s_note.desc_dram, s_note.desc_ptr);
        snprintf(out->abort_detail, sizeof(out->abort_detail), "%.*s",
                 (int)(sizeof(s_note.abort_dram) - 1), s_note.abort_dram);
        snprintf(out->task_name, sizeof(out->task_name), "%.*s",
                 (int)(sizeof(s_note.task_name) - 1), s_note.task_name);
        snprintf(out->page, sizeof(out->page), "%.*s",
                 (int)(sizeof(s_note.page) - 1), s_note.page);
        snprintf(out->op, sizeof(out->op), "%.*s",
                 (int)(sizeof(s_note.op) - 1), s_note.op);
    }
    s_note.consumed = 1;
    return true;
}
