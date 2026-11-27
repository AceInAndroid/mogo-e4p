#pragma once
#include <stdbool.h>

// 设置备份测试不启动系统日志服务，提供无副作用替身。
// Settings backup tests do not start the system-log runtime; provide no-op doubles.
static inline void system_log_set_enabled(bool enabled) { (void)enabled; }
static inline void system_log_critical(const char *category, const char *fmt, ...) {
    (void)category;
    (void)fmt;
}
