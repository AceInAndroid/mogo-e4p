/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：从 app_book 提取的阅读设置绘制与共用几何；调用方持有设置和页面状态。
 * English: Reader-setting painting and shared geometry extracted from app_book; callers own settings and page state.
 */
#include "../ui/ui_locale.h"
#include "ui_reader_settings.h"
#include "ui_kit.h"
#include <stdio.h>

static int settings_extra(unsigned scale, int maximum) {
    if (scale < 100) scale = 100;
    if (scale > 200) scale = 200;
    return (int)(scale - 100) * maximum / 100;
}

int ui_reader_settings_top(unsigned system_font_size) {
    return 412 - settings_extra(system_font_size, 140);
}

ui_reader_settings_group_t ui_reader_settings_group(int index) {
    static const ui_reader_settings_group_t groups[] = {
        UI_READER_SETTINGS_REFRESH, UI_READER_SETTINGS_REFRESH,
        UI_READER_SETTINGS_INPUT, UI_READER_SETTINGS_INPUT,
        UI_READER_SETTINGS_PAGE, UI_READER_SETTINGS_PAGE,
        UI_READER_SETTINGS_PAGE, UI_READER_SETTINGS_PAGE,
        UI_READER_SETTINGS_GROUP_COUNT, UI_READER_SETTINGS_INPUT,
        UI_READER_SETTINGS_REFRESH, UI_READER_SETTINGS_PAGE,
    };
    return index >= 0 && index < (int)(sizeof(groups) / sizeof(groups[0])) ? groups[index] : UI_READER_SETTINGS_GROUP_COUNT;
}

EpdRect ui_reader_settings_tab_rect(unsigned system_font_size, int index) {
    if (index < 0 || index >= UI_READER_SETTINGS_GROUP_COUNT) return (EpdRect){0, 0, 0, 0};
    return (EpdRect){36 + index * 208, ui_reader_settings_top(system_font_size) + 108, 196, 64};
}

EpdRect ui_reader_settings_rect(unsigned system_font_size, int index) {
    // 0:自动全刷 1:翻页效果 2:触摸区域 3:按键控制 4:状态栏 5:隐藏插图 6:竖排文字 7:页眉页脚 8:书内样式(已迁排版) 9:关闭触摸 10:AI与听书 11:屏幕方向
    static const int rows[] = {0, 1, 0, 1, 0, 4, 3, 1, 5, 2, 2, 2};
    if (index < 0 || index >= (int)(sizeof(rows) / sizeof(rows[0]))) return (EpdRect){0, 0, 0, 0};
    if (index == 8) return (EpdRect){0, 0, 0, 0};
    int extra = settings_extra(system_font_size, 28);
    return (EpdRect){36, ui_reader_settings_top(system_font_size) + 196 + rows[index] * (120 + extra),
                     612, 112 + extra};
}

void ui_reader_settings_switch(uint8_t *fb, EpdRect track, bool on) {
    ui_fill_round_rect(fb, track, 19, on ? 0x38 : 0xc4);
    int cx = track.x + (on ? 49 : 20);
    epd_fill_circle(cx, track.y + 19, 16, UI_GRAY_WHITE, fb);
    epd_draw_circle(cx, track.y + 19, 16, UI_GRAY_BLACK, fb);
}

static void draw_reading_card(uint8_t *fb, unsigned scale, int index, const char *title,
                              const char *value, bool cycle) {
    EpdRect card = ui_reader_settings_rect(scale, index);
    ui_text_box(fb, (EpdRect){card.x+20, card.y+8, 490, card.height/2-8}, 27, title, EPD_DRAW_ALIGN_LEFT, false);
    ui_text_box(fb, (EpdRect){card.x+20, card.y+card.height/2, 490, card.height/2-8}, 23, value, EPD_DRAW_ALIGN_LEFT, false);
    ui_draw_icon(fb, card.x+card.width-38, card.y+card.height/2, 30,
                 cycle ? UI_ICON_ROTATE_CW : UI_ICON_CHEVRON_RIGHT, 0x38);
    ui_hairline(fb, card.y+card.height-1, card.x+20, card.width-40, 0xa0);
}

static void draw_reading_toggle(uint8_t *fb, unsigned scale, int index, const char *title,
                                const char *detail, bool on) {
    EpdRect row = ui_reader_settings_rect(scale, index);
    ui_text_box(fb, (EpdRect){row.x+20, row.y+8, row.width-134, row.height/2-8}, 27, title, EPD_DRAW_ALIGN_LEFT, false);
    ui_text_box(fb, (EpdRect){row.x+20, row.y+row.height/2, row.width-134, row.height/2-8}, 21,
                detail ? detail : on ? "开启" : "关闭", EPD_DRAW_ALIGN_LEFT, false);
    ui_reader_settings_switch(fb, (EpdRect){row.x+row.width-90, row.y+row.height/2-19, 69, 39}, on);
    ui_hairline(fb, row.y+row.height-1, row.x+20, row.width-40, 0xa0);
}

void ui_reader_settings_draw(uint8_t *fb, const ui_reader_settings_values_t *values) {
    static const char *const tabs[] = {"触摸按键", "界面", "刷新服务"};
    static const char *const tap_labels[] = {
        "标准三区 · 中心唤醒",
        "上下分区 · 中心唤醒",
        "九宫格 · 自定义点按",
        "单手下一页 · 中心唤醒",
    };
    static const char *const orient_labels[] = {"锁定竖屏", "横屏（左旋）", "横屏（右旋）", "重力自动"};
    unsigned scale = values->system_font_size;
    for (int i = 0; i < UI_READER_SETTINGS_GROUP_COUNT; ++i) {
        EpdRect tab = ui_reader_settings_tab_rect(scale, i);
        bool selected = values->group == (ui_reader_settings_group_t)i;
        ui_fill_round_rect(fb, tab, 16, selected ? UI_GRAY_BLACK : 0xec);
        ui_text_box(fb, (EpdRect){tab.x+10, tab.y+6, tab.width-20, tab.height-12}, 25, tabs[i], EPD_DRAW_ALIGN_CENTER, selected);
    }
    if (values->group == UI_READER_SETTINGS_INPUT) {
        unsigned mode = values->tap_mode < 4 ? values->tap_mode : (values->grid_tap ? 2u : values->vertical_turn ? 1u : 0u);
        draw_reading_card(fb, scale, 2, "触摸区域", tap_labels[mode], false);
        draw_reading_card(fb, scale, 3, "按键控制", "短按、长按与双击动作", false);
        draw_reading_toggle(fb, scale, 9, "关闭触摸", "先在按键控制绑定触摸开关", values->touch_disabled);
    } else if (values->group == UI_READER_SETTINGS_PAGE) {
        draw_reading_toggle(fb, scale, 4, "状态栏", "阅读时显示时间与电量", values->statusbar);
        draw_reading_card(fb, scale, 7, "页眉页脚", "显示内容、栏高与进度条", false);
        unsigned om = values->orientation_mode < 4 ? values->orientation_mode : 0u;
        draw_reading_card(fb, scale, 11, "屏幕方向", orient_labels[om], true);
        draw_reading_toggle(fb, scale, 6, "竖排文字", "从右到左排列正文", values->vertical_text);
        draw_reading_toggle(fb, scale, 5, "隐藏插图", "跳过正文图片，保留原书文件", values->hide_images);
    } else if (values->group == UI_READER_SETTINGS_REFRESH) {
        char interval[24];
        if (values->full_pages) snprintf(interval, sizeof(interval), ui_tr("每 %u 页"), values->full_pages);
        else snprintf(interval, sizeof(interval), "%s", ui_tr("不强制"));
        draw_reading_card(fb, scale, 0, "自动全刷", interval, true);
        draw_reading_card(fb, scale, 1, "翻页效果", values->turn_effect ? "水波纹" : "普通", true);
        draw_reading_card(fb, scale, 10, "AI 听书与助手", "语速、音色与传书网页接口", false);
    }
}

EpdRect ui_reader_turn_mode_rect(unsigned mode) {
    // 2x2 卡片排布：0=标准三区(左上), 3=单手下一页(右上), 1=上下分区(左下), 2=九宫格(右下)
    // 2x2 card slots: 0=standard(TL), 3=one-hand(TR), 1=vertical(BL), 2=grid(BR).
    int col = -1, row = -1;
    if (mode == 0) { col = 0; row = 0; }
    else if (mode == 3) { col = 1; row = 0; }
    else if (mode == 1) { col = 0; row = 1; }
    else if (mode == 2) { col = 1; row = 1; }
    if (col < 0) return (EpdRect){0};
    return (EpdRect){36 + col * 314, 370 + row * 246, 298, 232};
}
EpdRect ui_reader_turn_center_rect(unsigned level) {
    return level < 3 ? (EpdRect){36 + (int)level * 208, 920, 196, 68} : (EpdRect){0};
}
EpdRect ui_reader_turn_shake_rect(void) { return (EpdRect){36, 1020, 612, 100}; }

void ui_reader_turn_settings_draw(uint8_t *fb, unsigned mode, uint8_t center_zone, bool shake) {
    static const unsigned order[4] = {0, 3, 1, 2};
    static const char *const titles[4] = {"标准三区", "上下分区", "九宫格", "单手下一页"};
    static const char *const details[4] = {"中唤醒 · 底部翻页", "上/中唤醒/下翻页", "九格自定义动作", "左右均下页·中唤醒"};
    for (unsigned k = 0; k < 4; ++k) {
        unsigned m = order[k];
        EpdRect card = ui_reader_turn_mode_rect(m);
        bool selected = mode == m;
        ui_fill_round_rect(fb, card, 20, selected ? 0xe8 : UI_GRAY_WHITE);
        ui_draw_control_frame(fb, card, 20, selected ? UI_GRAY_BLACK : 0x80);
        if (selected) ui_draw_control_frame(fb, (EpdRect){card.x+2, card.y+2, card.width-4, card.height-4}, 18, UI_GRAY_BLACK);
        EpdRect d = {card.x + 18, card.y + 18, 106, 128};
        ui_fill_round_rect(fb, d, 8, UI_GRAY_WHITE);
        ui_draw_control_frame(fb, d, 8, 0x60);
        if (m == 0 || m == 3) {
            ui_fill_rect_fast((EpdRect){d.x + 26, d.y + 1, 1, 104}, 0x60, fb);
            ui_fill_rect_fast((EpdRect){d.x + 80, d.y + 1, 1, 104}, 0x60, fb);
            ui_hairline(fb, d.y + 105, d.x + 1, 104, 0x60);
            ui_fill_round_rect(fb, (EpdRect){d.x + 30, d.y + 28, 46, 48}, 6, UI_GRAY_BLACK);
            ui_text_box(fb, (EpdRect){d.x + 30, d.y + 30, 46, 44}, 16, "菜单", EPD_DRAW_ALIGN_CENTER, true);
            ui_draw_icon(fb, d.x + 13, d.y + 52, 18, m == 3 ? UI_ICON_CHEVRON_RIGHT : UI_ICON_CHEVRON_LEFT, UI_GRAY_BLACK);
            ui_draw_icon(fb, d.x + 93, d.y + 52, 18, UI_ICON_CHEVRON_RIGHT, UI_GRAY_BLACK);
        } else if (m == 1) {
            ui_hairline(fb, d.y + 36, d.x + 1, 104, 0x60);
            ui_hairline(fb, d.y + 84, d.x + 1, 104, 0x60);
            ui_fill_round_rect(fb, (EpdRect){d.x + 28, d.y + 41, 50, 38}, 6, UI_GRAY_BLACK);
            ui_text_box(fb, (EpdRect){d.x + 28, d.y + 42, 50, 36}, 16, "菜单", EPD_DRAW_ALIGN_CENTER, true);
            ui_draw_icon(fb, d.x + 53, d.y + 18, 18, UI_ICON_CHEVRON_UP, UI_GRAY_BLACK);
            ui_draw_icon(fb, d.x + 53, d.y + 106, 18, UI_ICON_CHEVRON_DOWN, UI_GRAY_BLACK);
        } else {
            for (int g = 1; g < 3; ++g) {
                ui_fill_rect_fast((EpdRect){d.x + g * 106 / 3, d.y + 1, 1, 126}, 0x60, fb);
                ui_hairline(fb, d.y + g * 42, d.x + 1, 104, 0x60);
            }
            ui_fill_round_rect(fb, (EpdRect){d.x + 37, d.y + 44, 32, 38}, 6, UI_GRAY_BLACK);
            ui_text_box(fb, (EpdRect){d.x + 37, d.y + 45, 32, 36}, 18, "＋", EPD_DRAW_ALIGN_CENTER, true);
        }
        ui_text_box(fb, (EpdRect){card.x + 136, card.y + 24, card.width - 150, 44}, 25, titles[m], EPD_DRAW_ALIGN_LEFT, false);
        ui_text_box(fb, (EpdRect){card.x + 136, card.y + 78, card.width - 150, 68}, 18, details[m], EPD_DRAW_ALIGN_LEFT, false);
        epd_draw_circle(card.x + card.width - 28, card.y + card.height - 28, 11, UI_GRAY_BLACK, fb);
        if (selected) epd_fill_circle(card.x + card.width - 28, card.y + card.height - 28, 6, UI_GRAY_BLACK, fb);
    }
    ui_text_box(fb, (EpdRect){36, 876, 612, 36}, 22, "中心唤醒区大小（点击此区呼出菜单）", EPD_DRAW_ALIGN_LEFT, false);
    static const char *const sizes[3] = {"紧凑 34%", "标准 50%", "宽松 60%"};
    for (unsigned i = 0; i < 3; ++i) {
        EpdRect r = ui_reader_turn_center_rect(i);
        bool active = center_zone == i;
        ui_fill_round_rect(fb, r, 16, active ? UI_GRAY_BLACK : 0xec);
        ui_draw_control_frame(fb, r, 16, active ? UI_GRAY_BLACK : 0x90);
        ui_text_box(fb, ui_inset_rect(r, 6), 22, sizes[i], EPD_DRAW_ALIGN_CENTER, active);
    }
    EpdRect row = ui_reader_turn_shake_rect();
    ui_text_box(fb, (EpdRect){row.x+20, row.y+4, 440, 44}, 26, "晃动翻页", EPD_DRAW_ALIGN_LEFT, false);
    ui_text_box(fb, (EpdRect){row.x+20, row.y+50, 440, 38}, 20, "左晃上一页，右晃下一页", EPD_DRAW_ALIGN_LEFT, false);
    ui_reader_settings_switch(fb, (EpdRect){row.x+row.width-90, row.y+30, 69, 39}, shake);
}
