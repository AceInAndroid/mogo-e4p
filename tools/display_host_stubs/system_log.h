/* SPDX-License-Identifier: Apache-2.0
 * 中文：显示宿主测试用的系统日志无副作用替身。
 * English: No-op system-log stub for display host regressions.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

static inline void system_log_display_event(const char *category, const char *site, int err,
                                            int pclk_before, int pclk_after, int recovered,
                                            int64_t rec_ms, bool bulk_io, bool power_fault,
                                            bool main_fault, const char *extra) {
    (void)category; (void)site; (void)err; (void)pclk_before; (void)pclk_after;
    (void)recovered; (void)rec_ms; (void)bulk_io; (void)power_fault;
    (void)main_fault; (void)extra;
}
