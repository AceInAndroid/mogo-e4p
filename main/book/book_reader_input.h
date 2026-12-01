/* SPDX-License-Identifier: Apache-2.0
 * 中文：正文点按分区与九宫格几何。用户2026-11-10新增九格自定义动作；点按在抬起时直接提交。
 * English: Body tap regions and grid geometry. The 2026-11-10 user revision adds nine custom actions, committed on release.
 * 用户2026-11-11修复：左右留白归相邻正文边缘，不移动原有分区边界。
 * User fix 2026-11-11: map side margins to the adjacent body edge without moving existing region boundaries.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "epdiy.h"

/// 左右留白映射到最近的正文横坐标；屏外或正文上下之外返回 -1。
/// Map side margins to the nearest body x; return -1 off-screen or above/below the body.
static inline int book_reader_tap_x(EpdRect body, int screen_width, int x, int y) {
    if (body.width <= 0 || body.height <= 0 || x < 0 || x >= screen_width ||
        y < body.y || y >= body.y + body.height) return -1;
    if (x < body.x) return body.x;
    if (x >= body.x + body.width) return body.x + body.width - 1;
    return x;
}

static inline EpdRect book_reader_grid_cell(EpdRect body, unsigned cell) {
    if (cell >= 9 || body.width <= 0 || body.height <= 0) return (EpdRect){0};
    int col = (int)(cell % 3), row = (int)(cell / 3);
    int x = body.width * col / 3, y = body.height * row / 3;
    return (EpdRect){body.x + x, body.y + y,
        body.width * (col + 1) / 3 - x, body.height * (row + 1) / 3 - y};
}

static inline int book_reader_grid_hit(EpdRect body, int x, int y) {
    for (unsigned i = 0; i < 9; ++i) {
        EpdRect r = book_reader_grid_cell(body, i);
        if (r.width > 0 && r.height > 0 && x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height)
            return (int)i;
    }
    return -1;
}

/// 将正文所在阅读区域的上下留白投到首尾九宫格行，栏位区域仍被排除。
/// Project the reading area's vertical margins into the first/last grid rows while excluding chrome.
static inline int book_reader_grid_tap_y_in_area(EpdRect body, EpdRect area, int y) {
    if (body.width <= 0 || body.height <= 0 || area.width <= 0 || area.height <= 0 ||
        y < area.y || y >= area.y + area.height) return -1;
    if (y < body.y) return body.y;
    if (y >= body.y + body.height) return body.y + body.height - 1;
    return y;
}

/// rtl 表示竖排从右到左：横向分区的「上一页」在右半边，左右翻转。
/// rtl marks right-to-left vertical text: the previous-page half is the right one.
static inline int book_reader_tap_direction(EpdRect body, int x, int y, bool vertical, bool rtl) {
    if (x < body.x || x >= body.x + body.width || y < body.y || y >= body.y + body.height) return 0;
    if (vertical) return y < body.y + body.height / 3 ? -1 : 1;
    bool previous_half = rtl ? x >= body.x + body.width / 2 : x < body.x + body.width / 2;
    return previous_half ? -1 : 1;
}

/// 底部拇指翻页防误触带高度与左右边缘直翻宽度（逻辑像素）。
/// Bottom thumb-turn strip height and left/right edge-turn priority width in logical pixels.
#define BOOK_READER_THUMB_STRIP_PX 80
#define BOOK_READER_EDGE_TURN_PX 48

typedef enum {
    BOOK_TAP_NONE = 0,  ///< 无动作 / No action
    BOOK_TAP_PREV = 1,  ///< 上一页 / Previous page
    BOOK_TAP_NEXT = 2,  ///< 下一页 / Next page
    BOOK_TAP_TOOLS = 3, ///< 唤醒阅读菜单 / Wake reader menu
} book_reader_tap_result_t;

/// 中心唤醒区宽度百分比：0 紧凑(34%)、1 标准(50%)、2 宽松(60%)。
/// Center wake-zone width percent: 0 compact (34%), 1 standard (50%), 2 wide (60%).
static inline int book_reader_center_zone_percent(uint8_t center_size) {
    if (center_size == 0) return 34;
    if (center_size == 2) return 60;
    return 50;
}

/// 左右外缘 48px 直翻热区：优先翻页，跳过脚注与标注预览误触。
/// Left/right 48 px edge priority strips: turn pages directly, bypassing footnote/annotation hits.
static inline bool book_reader_is_edge_turn(EpdRect body, int screen_width, int x, int y) {
    if (body.width <= 0 || body.height <= 0 || screen_width <= 0) return false;
    if (y < body.y || y >= body.y + body.height) return false;
    return x < BOOK_READER_EDGE_TURN_PX || x >= screen_width - BOOK_READER_EDGE_TURN_PX;
}

/// WeRead 启发触摸分区解析：mode 0=标准三区、1=上下分区、3=单手下一页；中心区固定唤醒菜单。
/// WeRead-inspired tap-zone resolver: mode 0=standard 3-zone, 1=vertical, 3=one-hand next; center wakes menu.
static inline book_reader_tap_result_t book_reader_tap_resolve(
    EpdRect body, int screen_width, int screen_height, int x, int y,
    unsigned mode, uint8_t center_size, bool rtl) {
    if (body.width <= 0 || body.height <= 0 || screen_width <= 0 || screen_height <= 0) return BOOK_TAP_NONE;
    if (x < 0 || x >= screen_width || y < body.y || y >= body.y + body.height) return BOOK_TAP_NONE;
    int tx = x < body.x ? body.x : (x >= body.x + body.width ? body.x + body.width - 1 : x);
    int pct = book_reader_center_zone_percent(center_size);
    int mid_x = body.x + body.width / 2;
    int half_c = body.width * pct / 200;
    int c_left = mid_x - half_c;
    int c_right = mid_x + half_c;
    bool in_thumb_strip = y >= screen_height - BOOK_READER_THUMB_STRIP_PX;
    if (mode == 3) {
        if (in_thumb_strip) return BOOK_TAP_NEXT;
        if (tx >= c_left && tx < c_right) return BOOK_TAP_TOOLS;
        return BOOK_TAP_NEXT;
    }
    if (mode == 1) {
        int top_end = body.y + body.height * 28 / 100;
        int bot_start = body.y + body.height * 64 / 100;
        if (y < top_end) return BOOK_TAP_PREV;
        if (y < bot_start && !in_thumb_strip && tx >= c_left && tx < c_right) return BOOK_TAP_TOOLS;
        return BOOK_TAP_NEXT;
    }
    if (in_thumb_strip) {
        bool prev = rtl ? (tx >= mid_x) : (tx < mid_x);
        return prev ? BOOK_TAP_PREV : BOOK_TAP_NEXT;
    }
    if (tx >= c_left && tx < c_right) return BOOK_TAP_TOOLS;
    bool prev = rtl ? (tx >= c_right) : (tx < c_left);
    return prev ? BOOK_TAP_PREV : BOOK_TAP_NEXT;
}
