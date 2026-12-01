/*
 * SPDX-FileCopyrightText: 2026 mogo-e4p contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：设置页「伴侣与云同步」子页面，提供登录门控、6 位码绑定、刷新间隔与 0 流量直连入口。
 * English: Settings sub-page for companion & cloud sync: login gate, 6-digit pairing, interval and zero-traffic direct sync shortcuts.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "app.h"
#include "epdiy.h"
#include "ui_gesture.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SETTINGS_CLOUD_TRANSFER_NONE = 0,
    SETTINGS_CLOUD_TRANSFER_WIFI = 1,
    SETTINGS_CLOUD_TRANSFER_HOTSPOT = 2,
    SETTINGS_CLOUD_TRANSFER_USB = 3,
} settings_cloud_transfer_t;

/// 初始化伴侣与云同步子页状态快照；仅采样服务状态，不主动联网。/ Open sub-page snapshot without starting radio.
void settings_cloud_sync_open(void);

/// 离开子页或锁屏前收尾（退出 URL 键盘编辑并清理临时提示）。/ Close editor and clear temporary state on exit or lock.
void settings_cloud_sync_close(void);

/// 纯绘制伴侣与云同步页面；严禁在 render 内读写 NVS 或触发网络。/ Paint-only render using captured snapshot.
void settings_cloud_sync_render(uint8_t *fb);

/// 采样云同步与键盘周期状态，变化时返回需要重绘类型。/ Poll service and keyboard tick; return requested redraw mode.
app_redraw_t settings_cloud_sync_tick(app_ctx_t *ctx);

/// 处理子页触摸与手势，返回重绘类型；可能设置待跳转直连动作。/ Handle sub-page input and return redraw mode.
app_redraw_t settings_cloud_sync_gesture(app_ctx_t *ctx, const ui_gesture_event_t *event);

/// 消费内部返回（确认框或 URL 编辑）；false 时由设置主控退回上级。/ Consume internal back; false delegates to settings parent.
bool settings_cloud_sync_back(void);

/// 当前是否处于服务器地址键盘编辑视图。/ Whether the ASCII URL keyboard view is currently active.
bool settings_cloud_sync_editing_url(void);

/// 消费用户点击的 0 流量本地直连跳转请求。/ Consume pending local direct-transfer launch request.
settings_cloud_transfer_t settings_cloud_sync_take_transfer(void);

#ifdef __cplusplus
}
#endif
