/*
 * SPDX-FileCopyrightText: 2026 mogo-e4p contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：伴侣与云同步设置子页交互与绘制（登录门控、6 位绑定码、拉取与 0 流量直连快捷入口）。
 * English: Companion & cloud sync settings sub-page rendering and input (login gate, 6-digit pairing, pull & direct transfer).
 */

#include "settings_cloud_sync.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "cloud_sync_service.h"
#include "esp_timer.h"
#include "ui_keyboard.h"
#include "ui_kit.h"
#include "ui_nav.h"
#include "ui_reader_settings.h"
#include "ui_text_input.h"

/* ---- 状态与几何 / State and layout geometry ---- */

typedef enum {
    CLOUD_VIEW_HOME = 0,
    CLOUD_VIEW_UNBIND_CONFIRM,
    CLOUD_VIEW_SERVER_URL,
} cloud_view_t;

typedef enum {
    CLOUD_CTRL_PAIR_ACTION = 0,
    CLOUD_CTRL_PAIR_CANCEL,
    CLOUD_CTRL_UNBIND,
    CLOUD_CTRL_URL_UNBOUND,
    CLOUD_CTRL_SYNC_NOW,
    CLOUD_CTRL_INTERVAL,
    CLOUD_CTRL_BLE_WAKE,
    CLOUD_CTRL_URL_BOUND,
    CLOUD_CTRL_DIRECT_WIFI,
    CLOUD_CTRL_DIRECT_HOTSPOT,
    CLOUD_CTRL_DIRECT_USB,
    CLOUD_CTRL_UNBIND_CONFIRM,
    CLOUD_CTRL_UNBIND_CANCEL,
    CLOUD_CTRL_URL_RESET,
} cloud_ctrl_t;

static cloud_view_t s_view;
static cloud_sync_status_t s_model;
static char s_notice[96];
static settings_cloud_transfer_t s_pending_transfer;
static int64_t s_next_poll_ms;

static char s_url_buf[CLOUD_SYNC_URL_MAX];
static ui_text_edit_t s_url_edit;
static char s_url_notice[80];

static EpdRect ctrl_rect(cloud_ctrl_t c) {
    switch (c) {
        case CLOUD_CTRL_PAIR_ACTION: return (EpdRect){36, 368, 612, 74};
        case CLOUD_CTRL_PAIR_CANCEL: return (EpdRect){512, 168, 118, 48};
        case CLOUD_CTRL_UNBIND: return (EpdRect){512, 168, 118, 48};
        case CLOUD_CTRL_URL_UNBOUND: return (EpdRect){36, 464, 612, 76};
        case CLOUD_CTRL_SYNC_NOW: return (EpdRect){36, 330, 612, 81};
        case CLOUD_CTRL_INTERVAL: return (EpdRect){36, 411, 612, 81};
        case CLOUD_CTRL_BLE_WAKE: return (EpdRect){36, 492, 612, 81};
        case CLOUD_CTRL_URL_BOUND: return (EpdRect){36, 573, 612, 81};
        case CLOUD_CTRL_DIRECT_WIFI: return (EpdRect){54, 772, 184, 88};
        case CLOUD_CTRL_DIRECT_HOTSPOT: return (EpdRect){250, 772, 184, 88};
        case CLOUD_CTRL_DIRECT_USB: return (EpdRect){446, 772, 184, 88};
        case CLOUD_CTRL_UNBIND_CONFIRM: return (EpdRect){36, 500, 294, 76};
        case CLOUD_CTRL_UNBIND_CANCEL: return (EpdRect){354, 500, 294, 76};
        case CLOUD_CTRL_URL_RESET: return (EpdRect){36, 356, 232, 58};
    }
    return (EpdRect){0};
}

static EpdRect url_field_rect(void) { return (EpdRect){36, 243, 612, 82}; }

/* ---- 文案与绘制辅助 / Copy and paint helpers ---- */

static void capture_model(void) { s_model = cloud_sync_status(); }

static const char *interval_label(cloud_sync_interval_t interval) {
    switch (interval) {
        case CLOUD_SYNC_INTERVAL_OFF: return "仅手动";
        case CLOUD_SYNC_INTERVAL_ON_WAKE: return "亮屏联网时";
        case CLOUD_SYNC_INTERVAL_30M: return "每 30 分钟";
        case CLOUD_SYNC_INTERVAL_2H: return "每 2 小时";
        case CLOUD_SYNC_INTERVAL_6H: return "每 6 小时";
        default: return "仅手动";
    }
}

static void text(uint8_t *fb, EpdRect box, int px, const char *label, bool center) {
    ui_text_box(fb, box, px, label, center ? EPD_DRAW_ALIGN_CENTER : EPD_DRAW_ALIGN_LEFT, false);
}

static void border(uint8_t *fb, EpdRect r, int radius) {
    ui_draw_round_rect(fb, r, radius, 0x50);
    ui_draw_round_rect(fb, (EpdRect){r.x + 1, r.y + 1, r.width - 2, r.height - 2}, radius - 1, 0x50);
}

static void rule(uint8_t *fb, int y) { ui_fill_rect_fast((EpdRect){54, y, 576, 2}, 0xb0, fb); }

static void draw_button(uint8_t *fb, EpdRect r, const char *label, int px, bool dark) {
    ui_fill_round_rect(fb, r, 16, dark ? UI_GRAY_BLACK : UI_GRAY_WHITE);
    if (!dark) border(fb, r, 16);
    ui_text_box(fb, (EpdRect){r.x + 8, r.y + 4, r.width - 16, r.height - 8}, px, label,
                EPD_DRAW_ALIGN_CENTER, dark);
}

static void draw_header(uint8_t *fb, const char *title) {
    ui_clear_page(fb);
    ui_nav_status(fb);
    ui_nav_back(fb, 36, 79);
    text(fb, (EpdRect){124, 79, 436, 56}, 34, title, true);
    ui_nav_draw(fb, 3);
}

static void draw_row(uint8_t *fb, EpdRect r, const char *label, const char *value, bool arrow) {
    ui_text_box(fb, (EpdRect){r.x + 22, r.y + 18, 250, 44}, 26, label, EPD_DRAW_ALIGN_LEFT, false);
    if (value && value[0]) {
        int right_pad = arrow ? 52 : 24;
        int vw = r.width - 280 - right_pad;
        if (vw > 0) {
            ui_text_value_box(fb, (EpdRect){r.x + r.width - right_pad - vw, r.y + 20, vw, 40},
                              22, value, EPD_DRAW_ALIGN_RIGHT, false);
        }
    }
    if (arrow) ui_draw_icon(fb, r.x + r.width - 30, r.y + r.height / 2, 24, UI_ICON_CHEVRON_RIGHT, UI_GRAY_BLACK);
}

static void format_spaced_code(const char *code, char *out, size_t cap) {
    if (!code || !code[0]) {
        snprintf(out, cap, "- - -  - - -");
        return;
    }
    size_t len = strlen(code);
    if (len >= 6) {
        snprintf(out, cap, "%c %c %c   %c %c %c", code[0], code[1], code[2], code[3], code[4], code[5]);
    } else {
        snprintf(out, cap, "%s", code);
    }
}

static void format_last_sync(uint32_t utc_sec, char *out, size_t cap) {
    if (!utc_sec) {
        snprintf(out, cap, "上次云同步：尚未拉取");
        return;
    }
    time_t local = (time_t)utc_sec + 8 * 3600;
    struct tm tm;
    if (gmtime_r(&local, &tm)) {
        snprintf(out, cap, "上次同步：%02d-%02d %02d:%02d（已应用 %u 项）",
                 tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, s_model.last_applied);
    } else {
        snprintf(out, cap, "已完成云同步（已应用 %u 项）", s_model.last_applied);
    }
}

static void trim_url_for_value(const char *url, char *out, size_t cap) {
    if (!url || !url[0]) {
        snprintf(out, cap, "-");
        return;
    }
    const char *host = strstr(url, "://");
    host = host ? host + 3 : url;
    size_t len = strlen(host);
    if (len <= 24) {
        if (len >= cap) len = cap - 1;
        memcpy(out, host, len);
        out[len] = '\0';
        return;
    }
    snprintf(out, cap, "%.21s...", host);
}

static void draw_direct_shortcuts(uint8_t *fb) {
    EpdRect card = {36, 672, 612, 212};
    border(fb, card, 22);
    text(fb, (EpdRect){58, 690, 568, 36}, 24, "0 流量本地直连（无需登录）", false);
    text(fb, (EpdRect){58, 728, 568, 30}, 19, "同网、热点或 USB-C 直连传图与传书，不消耗云端流量", false);
    draw_button(fb, ctrl_rect(CLOUD_CTRL_DIRECT_WIFI), "局域网直连", 21, false);
    draw_button(fb, ctrl_rect(CLOUD_CTRL_DIRECT_HOTSPOT), "热点直连", 21, false);
    draw_button(fb, ctrl_rect(CLOUD_CTRL_DIRECT_USB), "USB-C 同步", 21, false);
}

static void draw_unbound(uint8_t *fb) {
    EpdRect card = {36, 152, 612, 198};
    border(fb, card, 22);
    if (s_model.state == CLOUD_SYNC_PAIRING && s_model.pair_code[0]) {
        char code_line[32];
        format_spaced_code(s_model.pair_code, code_line, sizeof(code_line));
        text(fb, (EpdRect){58, 170, 430, 36}, 23, "请在手机伴侣 App 输入绑定码", false);
        draw_button(fb, ctrl_rect(CLOUD_CTRL_PAIR_CANCEL), "取消", 21, false);
        ui_text_fixed_vc(fb, 342, 250, 48, code_line, EPD_DRAW_ALIGN_CENTER, false);
        char hint[96];
        snprintf(hint, sizeof(hint), "约 %u 秒内有效 · 正在等待账号确认...",
                 (unsigned)s_model.pair_remaining_s);
        text(fb, (EpdRect){58, 302, 568, 30}, 19, hint, true);
    } else {
        ui_draw_icon(fb, 74, 194, 30, UI_ICON_LOCK, UI_GRAY_BLACK);
        text(fb, (EpdRect){102, 172, 520, 40}, 27, "未登录 · 云同步已锁定", false);
        text(fb, (EpdRect){58, 222, 568, 56}, 20,
             "使用远程云同步前，需先在手机伴侣 App 登录账号并输入下方 6 位码完成设备绑定。", false);
        const char *msg = s_notice[0] ? s_notice : s_model.message;
        if (msg && msg[0]) {
            text(fb, (EpdRect){58, 294, 568, 32}, 19, msg, false);
        }
    }

    const char *pair_btn = s_model.state == CLOUD_SYNC_PAIRING ? "等待伴侣 App 确认..." : "获取 6 位绑定码";
    draw_button(fb, ctrl_rect(CLOUD_CTRL_PAIR_ACTION), pair_btn, 25,
                s_model.state != CLOUD_SYNC_PAIRING);

    EpdRect url_card = ctrl_rect(CLOUD_CTRL_URL_UNBOUND);
    border(fb, url_card, 20);
    char short_url[40];
    trim_url_for_value(s_model.server_url, short_url, sizeof(short_url));
    draw_row(fb, url_card, "云服务器地址", short_url, true);

    draw_direct_shortcuts(fb);
}

static void draw_bound(uint8_t *fb) {
    EpdRect card = {36, 152, 612, 162};
    border(fb, card, 22);
    ui_draw_icon(fb, 74, 192, 28, UI_ICON_CHECK, UI_GRAY_BLACK);
    char title[96];
    snprintf(title, sizeof(title), "已绑定：%s",
             s_model.account_hint[0] ? s_model.account_hint : "Mogo 账号");
    text(fb, (EpdRect){102, 170, 400, 40}, 26, title, false);
    draw_button(fb, ctrl_rect(CLOUD_CTRL_UNBIND), "解绑", 21, false);

    char line2[96];
    if (s_model.busy) {
        snprintf(line2, sizeof(line2), "%s", s_model.message[0] ? s_model.message : "正在同步...");
    } else if (s_model.ota_ready && s_model.ota_version[0]) {
        snprintf(line2, sizeof(line2), "云端有新版本 %s，请前往「系统升级」安装", s_model.ota_version);
    } else {
        format_last_sync(s_model.last_sync_utc, line2, sizeof(line2));
    }
    text(fb, (EpdRect){58, 224, 568, 34}, 20, line2, false);

    const char *line3 = s_notice[0] ? s_notice : (s_model.message[0] ? s_model.message : s_model.server_url);
    text(fb, (EpdRect){58, 266, 568, 30}, 19, line3, false);

    EpdRect menu = {36, 330, 612, 324};
    border(fb, menu, 22);
    draw_row(fb, ctrl_rect(CLOUD_CTRL_SYNC_NOW), "立即刷新同步",
             s_model.busy ? "同步中..." : "立即检查", true);
    rule(fb, 411);
    draw_row(fb, ctrl_rect(CLOUD_CTRL_INTERVAL), "自动同步频率",
             interval_label(s_model.interval), false);
    rule(fb, 492);
    draw_row(fb, ctrl_rect(CLOUD_CTRL_BLE_WAKE), "蓝牙唤醒直连", NULL, false);
    ui_reader_settings_switch(fb, (EpdRect){544, 514, 78, 38}, s_model.ble_wake_enabled);
    rule(fb, 573);
    char short_url[40];
    trim_url_for_value(s_model.server_url, short_url, sizeof(short_url));
    draw_row(fb, ctrl_rect(CLOUD_CTRL_URL_BOUND), "云服务器地址", short_url, true);

    draw_direct_shortcuts(fb);
}

static void draw_unbind_confirm(uint8_t *fb) {
    draw_header(fb, "解绑伴侣账号");
    EpdRect card = {36, 200, 612, 240};
    border(fb, card, 22);
    text(fb, (EpdRect){64, 228, 556, 42}, 28, "确认解除当前账号绑定？", false);
    text(fb, (EpdRect){64, 286, 556, 120}, 22,
         "解绑会清除本机访问令牌和蓝牙唤醒密钥，云端自动与手动拉取同步将被关闭；本地局域网/热点/USB-C 直连不受影响。",
         false);
    draw_button(fb, ctrl_rect(CLOUD_CTRL_UNBIND_CONFIRM), "确认解绑", 23, true);
    draw_button(fb, ctrl_rect(CLOUD_CTRL_UNBIND_CANCEL), "取消", 23, false);
}

static void draw_server_url_editor(uint8_t *fb) {
    draw_header(fb, "云服务器地址");
    ui_text(fb, 642, 95, 24, "完成", EPD_DRAW_ALIGN_RIGHT, false);
    text(fb, (EpdRect){36, 198, 612, 36}, 21, "输入伴侣云后端 HTTPS 地址（例如 https://...）", false);
    ui_text_input_draw(fb, &s_url_edit, url_field_rect(), 24, false, NULL);
    draw_button(fb, ctrl_rect(CLOUD_CTRL_URL_RESET), "恢复默认地址", 21, false);
    if (s_url_notice[0]) {
        ui_text_fixed_vc(fb, 36, 456, 22, s_url_notice, EPD_DRAW_ALIGN_LEFT, false);
    }
    ui_keyboard_draw(fb, 560);
}

/* ---- URL 键盘编辑辅助 / Server URL keyboard helpers ---- */

static void open_url_editor(void) {
    snprintf(s_url_buf, sizeof(s_url_buf), "%s",
             s_model.server_url[0] ? s_model.server_url : CLOUD_SYNC_DEFAULT_URL);
    ui_text_edit_init(&s_url_edit, s_url_buf, sizeof(s_url_buf));
    s_url_notice[0] = 0;
    s_view = CLOUD_VIEW_SERVER_URL;
    ui_keyboard_begin(&s_url_edit, true);
}

static void close_url_editor(void) {
    ui_keyboard_end();
    s_url_notice[0] = 0;
    s_view = CLOUD_VIEW_HOME;
}

static app_redraw_t save_url_editor(void) {
    if (ui_keyboard_pending()) {
        snprintf(s_url_notice, sizeof(s_url_notice), "请先完成当前输入");
        return APP_REDRAW_PAGE;
    }
    if (!cloud_sync_valid_url(s_url_buf)) {
        snprintf(s_url_notice, sizeof(s_url_notice), "地址无效，请使用合法的 https:// 域名或路径");
        return APP_REDRAW_PAGE;
    }
    if (cloud_sync_set_server_url(s_url_buf) != ESP_OK) {
        snprintf(s_url_notice, sizeof(s_url_notice), "保存失败，请重试");
        return APP_REDRAW_PAGE;
    }
    close_url_editor();
    capture_model();
    snprintf(s_notice, sizeof(s_notice), "已更新云服务器地址");
    return APP_REDRAW_PAGE;
}

static bool handle_direct_shortcut(int x, int y) {
    if (ui_rect_hit(ctrl_rect(CLOUD_CTRL_DIRECT_WIFI), x, y)) {
        s_pending_transfer = SETTINGS_CLOUD_TRANSFER_WIFI;
        return true;
    }
    if (ui_rect_hit(ctrl_rect(CLOUD_CTRL_DIRECT_HOTSPOT), x, y)) {
        s_pending_transfer = SETTINGS_CLOUD_TRANSFER_HOTSPOT;
        return true;
    }
    if (ui_rect_hit(ctrl_rect(CLOUD_CTRL_DIRECT_USB), x, y)) {
        s_pending_transfer = SETTINGS_CLOUD_TRANSFER_USB;
        return true;
    }
    return false;
}

/* ---- 公开生命周期 / Public sub-page lifecycle ---- */

void settings_cloud_sync_open(void) {
    s_view = CLOUD_VIEW_HOME;
    s_notice[0] = 0;
    s_url_notice[0] = 0;
    s_pending_transfer = SETTINGS_CLOUD_TRANSFER_NONE;
    s_next_poll_ms = 0;
    capture_model();
}

void settings_cloud_sync_close(void) {
    if (s_view == CLOUD_VIEW_SERVER_URL) {
        ui_keyboard_end();
    }
    s_view = CLOUD_VIEW_HOME;
    s_notice[0] = 0;
    s_url_notice[0] = 0;
    s_pending_transfer = SETTINGS_CLOUD_TRANSFER_NONE;
}

void settings_cloud_sync_render(uint8_t *fb) {
    if (!fb) return;
    if (s_view == CLOUD_VIEW_UNBIND_CONFIRM) {
        draw_unbind_confirm(fb);
        return;
    }
    if (s_view == CLOUD_VIEW_SERVER_URL) {
        draw_server_url_editor(fb);
        return;
    }
    draw_header(fb, "伴侣与云同步");
    if (!s_model.bound) draw_unbound(fb);
    else draw_bound(fb);
}

app_redraw_t settings_cloud_sync_tick(app_ctx_t *ctx) {
    if (!ctx) return APP_REDRAW_NONE;
    if (s_view == CLOUD_VIEW_SERVER_URL) {
        if (ctx->consumed) return APP_REDRAW_NONE;
        bool held = !ctx->released && ctx->touch && ctx->touch->touched && ctx->touch->count == 1;
        if (ui_keyboard_hold_tick(held, ctx->touch ? ctx->touch->x : 0,
                                  ctx->touch ? ctx->touch->y : 0, ctx->now_ms) == UI_KEYBOARD_CHANGED) {
            return APP_REDRAW_PAGE;
        }
        if (ui_keyboard_idle_tick(ctx->touch && ctx->touch->touched, ctx->now_ms) == UI_KEYBOARD_CHANGED) {
            return APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }
    if (ctx->touch && ctx->touch->touched) return APP_REDRAW_NONE;
    if (ctx->now_ms < s_next_poll_ms) return APP_REDRAW_NONE;
    s_next_poll_ms = ctx->now_ms + (s_model.busy || s_model.state == CLOUD_SYNC_PAIRING ? 1000 : 3000);
    cloud_sync_status_t next = cloud_sync_status();
    if (memcmp(&next, &s_model, sizeof(next)) != 0) {
        s_model = next;
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

app_redraw_t settings_cloud_sync_gesture(app_ctx_t *ctx, const ui_gesture_event_t *event) {
    if (!ctx || !event) return APP_REDRAW_NONE;

    if (s_view == CLOUD_VIEW_SERVER_URL) {
        if (event->type == UI_GESTURE_PRESS) {
            return ui_keyboard_press(event->x0, event->y0, 560, ctx->now_ms) ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
        }
        bool feedback = event->type != UI_GESTURE_LONG_PRESS && ui_keyboard_release();
        if (event->type == UI_GESTURE_SWIPE_L || event->type == UI_GESTURE_SWIPE_R) {
            bool page = ui_keyboard_page(event->type == UI_GESTURE_SWIPE_L ? 1 : -1);
            return (page || feedback) ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
        }
        if (event->type != UI_GESTURE_TAP) return feedback ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
        int x = event->x0, y = event->y0;
        if (y < 160) {
            if (x > 510) return save_url_editor();
            return APP_REDRAW_NONE;
        }
        if (ui_rect_hit(ctrl_rect(CLOUD_CTRL_URL_RESET), x, y)) {
            snprintf(s_url_buf, sizeof(s_url_buf), "%s", CLOUD_SYNC_DEFAULT_URL);
            ui_text_edit_init(&s_url_edit, s_url_buf, sizeof(s_url_buf));
            s_url_notice[0] = 0;
            return APP_REDRAW_PAGE;
        }
        if (ui_text_input_tap(&s_url_edit, url_field_rect(), 24, false, NULL, x, y)) {
            return APP_REDRAW_PAGE;
        }
        ui_keyboard_result_t res = ui_keyboard_tap(x, y, 560, esp_timer_get_time() / 1000);
        if (res == UI_KEYBOARD_DONE) return save_url_editor();
        return res == UI_KEYBOARD_CHANGED ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
    }

    if (event->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    int x = event->x0, y = event->y0;
    if (x < 36 || x >= 648 || y < 150 || y >= UI_NAV_TOUCH_TOP) return APP_REDRAW_NONE;

    if (s_view == CLOUD_VIEW_UNBIND_CONFIRM) {
        if (ui_rect_hit(ctrl_rect(CLOUD_CTRL_UNBIND_CANCEL), x, y)) {
            s_view = CLOUD_VIEW_HOME;
            return APP_REDRAW_PAGE;
        }
        if (ui_rect_hit(ctrl_rect(CLOUD_CTRL_UNBIND_CONFIRM), x, y)) {
            esp_err_t err = cloud_sync_unbind();
            s_view = CLOUD_VIEW_HOME;
            capture_model();
            snprintf(s_notice, sizeof(s_notice), err == ESP_OK ? "已解除账号绑定" : "解绑失败，请重试");
            return APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }

    if (handle_direct_shortcut(x, y)) return APP_REDRAW_NONE;

    if (!s_model.bound) {
        if (s_model.state == CLOUD_SYNC_PAIRING && ui_rect_hit(ctrl_rect(CLOUD_CTRL_PAIR_CANCEL), x, y)) {
            cloud_sync_cancel();
            capture_model();
            snprintf(s_notice, sizeof(s_notice), "已取消绑定");
            return APP_REDRAW_PAGE;
        }
        if (s_model.state != CLOUD_SYNC_PAIRING && ui_rect_hit(ctrl_rect(CLOUD_CTRL_PAIR_ACTION), x, y)) {
            esp_err_t err = cloud_sync_start_pair();
            capture_model();
            if (err != ESP_OK) {
                snprintf(s_notice, sizeof(s_notice), "请先连接 Wi-Fi 或确认地址配置");
            } else {
                s_notice[0] = 0;
            }
            return APP_REDRAW_PAGE;
        }
        if (ui_rect_hit(ctrl_rect(CLOUD_CTRL_URL_UNBOUND), x, y)) {
            open_url_editor();
            return APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }

    if (ui_rect_hit(ctrl_rect(CLOUD_CTRL_UNBIND), x, y)) {
        s_view = CLOUD_VIEW_UNBIND_CONFIRM;
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(ctrl_rect(CLOUD_CTRL_SYNC_NOW), x, y)) {
        if (!s_model.busy) {
            esp_err_t err = cloud_sync_start_sync(true);
            capture_model();
            if (err != ESP_OK) snprintf(s_notice, sizeof(s_notice), "同步启动失败，请检查网络或电源状态");
            else s_notice[0] = 0;
        }
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(ctrl_rect(CLOUD_CTRL_INTERVAL), x, y)) {
        cloud_sync_interval_t next = (cloud_sync_interval_t)((s_model.interval + 1) % CLOUD_SYNC_INTERVAL_COUNT);
        if (cloud_sync_set_interval(next) == ESP_OK) {
            capture_model();
            s_notice[0] = 0;
        } else {
            snprintf(s_notice, sizeof(s_notice), "保存自动同步频率失败");
        }
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(ctrl_rect(CLOUD_CTRL_BLE_WAKE), x, y)) {
        if (cloud_sync_set_ble_wake(!s_model.ble_wake_enabled) == ESP_OK) {
            capture_model();
            s_notice[0] = 0;
        } else {
            snprintf(s_notice, sizeof(s_notice), "保存蓝牙唤醒开关失败");
        }
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(ctrl_rect(CLOUD_CTRL_URL_BOUND), x, y)) {
        open_url_editor();
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

bool settings_cloud_sync_back(void) {
    if (s_view == CLOUD_VIEW_SERVER_URL) {
        close_url_editor();
        return true;
    }
    if (s_view == CLOUD_VIEW_UNBIND_CONFIRM) {
        s_view = CLOUD_VIEW_HOME;
        return true;
    }
    return false;
}

bool settings_cloud_sync_editing_url(void) { return s_view == CLOUD_VIEW_SERVER_URL; }

settings_cloud_transfer_t settings_cloud_sync_take_transfer(void) {
    settings_cloud_transfer_t act = s_pending_transfer;
    s_pending_transfer = SETTINGS_CLOUD_TRANSFER_NONE;
    return act;
}
