/*
 * 开机一次性续读准入；主循环持有副本，不引用启动栈。
 * One-shot boot reader admission; the loop owns a copy, never a boot-stack pointer.
 * 冻结（用户2026-11-30修订）：慢 SD 先进入可交互首页，首帧后三秒内等待；
 * 输入、导航、介质不可用或开书失败永久取消；就绪介质仍直接续读。
 * Frozen (user revision 2026-11-30): pending SD boots enter interactive Home;
 * allow three seconds after its first frame, and permanently yield to input,
 * navigation, unavailable media or an unsuccessful open. Ready media opens directly.
 */
#pragma once

#include "boot_state.h"

typedef struct {
    /// 自有路径副本。/ Owned path copy.
    char path[PICO_BOOT_PATH_MAX];
    /// 首帧后设置的绝对截止时间。/ Absolute deadline set after the first frame.
    int64_t deadline_ms;
    /// 取消或尝试开书后永久清除。/ Cleared permanently on cancellation or an open attempt.
    bool pending;
} app_boot_resume_t;

/// 就绪介质立即开书，否则复制探测中的 SD 目标。/ Open ready media or copy an in-flight SD target for the loop.
bool app_boot_resume_prepare(app_boot_resume_t *resume, const char *path);
/// 首页首帧后启动交互窗口。/ Start the interactive window after Home's first presentation.
void app_boot_resume_start(app_boot_resume_t *resume, int64_t now_ms);
/// 永久取消本次启动请求。/ Permanently cancel this boot request.
void app_boot_resume_cancel(app_boot_resume_t *resume);
/// 本轮输入与导航处理后调用，开书前先消费请求。/ Poll after input/navigation, consuming before an open attempt.
bool app_boot_resume_poll(app_boot_resume_t *resume, int64_t now_ms, bool interrupted);
