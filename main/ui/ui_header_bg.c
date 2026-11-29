/*
 * SPDX-FileCopyrightText: 2026 chopper1026
 * SPDX-License-Identifier: LicenseRef-Kiikoread-Personal-Study-1.0
 *
 * 中文：四个主页面共用的顶部二十四节气主题背景缓存与前景护边合成实现。
 * English: Shared 24-solar-term header background cache and foreground-halo compositor implementation.
 */
#include "ui_header_bg.h"
#include "ui_image_dither.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#ifndef UI_HEADER_BG_HOST_ONLY
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "image_decode.h"
#include "theme_bg_service.h"
#include "ui_kit.h"
#endif

#define PACKED_ROW_BYTES (UI_HEADER_BG_WIDTH / 2)
#define PACKED_BYTES (PACKED_ROW_BYTES * UI_HEADER_BG_HEIGHT)
#define WORK_PLANE_BYTES (UI_HEADER_BG_WIDTH * UI_HEADER_BG_ACTIVE_HEIGHT)
#define REGION_BIT_BYTES ((WORK_PLANE_BYTES + 7) / 8)

static inline uint8_t packed_get(const uint8_t *buf, int stride, int x, int y) {
    uint8_t b = buf[y * stride + (x >> 1)];
    return (x & 1) ? (uint8_t)(b & 0x0Fu) : (uint8_t)(b >> 4);
}

static inline void packed_set(uint8_t *buf, int stride, int x, int y, uint8_t nib) {
    uint8_t *p = &buf[y * stride + (x >> 1)];
    if (x & 1) *p = (uint8_t)((*p & 0xF0u) | (nib & 0x0Fu));
    else *p = (uint8_t)((*p & 0x0Fu) | ((nib & 0x0Fu) << 4));
}

static void dilate_h(const uint8_t *src, uint8_t *dst, int w, int h, int radius) {
    for (int y = 0; y < h; ++y) {
        const uint8_t *srow = src + y * w;
        uint8_t *drow = dst + y * w;
        int active = 0;
        int init_end = radius < w ? radius : w - 1;
        for (int x = 0; x <= init_end; ++x) {
            if (srow[x]) ++active;
        }
        for (int x = 0; x < w; ++x) {
            drow[x] = active > 0 ? 255u : 0u;
            int out_x = x - radius;
            if (out_x >= 0 && srow[out_x]) --active;
            int in_x = x + radius + 1;
            if (in_x < w && srow[in_x]) ++active;
        }
    }
}

static void dilate_v(const uint8_t *src, uint8_t *dst, int w, int h, int radius) {
    for (int x = 0; x < w; ++x) {
        int active = 0;
        int init_end = radius < h ? radius : h - 1;
        for (int y = 0; y <= init_end; ++y) {
            if (src[y * w + x]) ++active;
        }
        for (int y = 0; y < h; ++y) {
            dst[y * w + x] = active > 0 ? 255u : 0u;
            int out_y = y - radius;
            if (out_y >= 0 && src[out_y * w + x]) --active;
            int in_y = y + radius + 1;
            if (in_y < h && src[in_y * w + x]) ++active;
        }
    }
}

static void box_blur_h(const uint8_t *src, uint8_t *dst, int w, int h, int radius) {
    const int div = 2 * radius + 1;
    const int half = radius;
    for (int y = 0; y < h; ++y) {
        const uint8_t *srow = src + y * w;
        uint8_t *drow = dst + y * w;
        int sum = 0;
        int init_end = radius < w ? radius : w - 1;
        for (int x = 0; x <= init_end; ++x) sum += srow[x];
        for (int x = 0; x < w; ++x) {
            drow[x] = (uint8_t)((sum + half) / div);
            int out_x = x - radius;
            if (out_x >= 0) sum -= srow[out_x];
            int in_x = x + radius + 1;
            if (in_x < w) sum += srow[in_x];
        }
    }
}

static void box_blur_v(const uint8_t *src, uint8_t *dst, int w, int h, int radius) {
    const int div = 2 * radius + 1;
    const int half = radius;
    for (int x = 0; x < w; ++x) {
        int sum = 0;
        int init_end = radius < h ? radius : h - 1;
        for (int y = 0; y <= init_end; ++y) sum += src[y * w + x];
        for (int y = 0; y < h; ++y) {
            dst[y * w + x] = (uint8_t)((sum + half) / div);
            int out_y = y - radius;
            if (out_y >= 0) sum -= src[out_y * w + x];
            int in_y = y + radius + 1;
            if (in_y < h) sum += src[in_y * w + x];
        }
    }
}

static bool clip_area(EpdRect area, int max_w, int max_h, int *x0, int *y0, int *w, int *h) {
    int left = area.x < 0 ? 0 : area.x;
    int top = area.y < 0 ? 0 : area.y;
    int right = area.x + area.width;
    int bottom = area.y + area.height;
    if (right > max_w) right = max_w;
    if (bottom > max_h) bottom = max_h;
    if (right <= left || bottom <= top) return false;
    *x0 = left;
    *y0 = top;
    *w = right - left;
    *h = bottom - top;
    return true;
}

static void mark_extra_protection(uint8_t *seed, int x0, int y0, int w, int h,
                                  const ui_header_bg_protect_t *protect) {
    if (!protect) return;
    if (protect->has_circle && protect->circle_r > 0) {
        int r2 = protect->circle_r * protect->circle_r;
        int min_y = protect->circle_cy - protect->circle_r;
        int max_y = protect->circle_cy + protect->circle_r;
        int min_x = protect->circle_cx - protect->circle_r;
        int max_x = protect->circle_cx + protect->circle_r;
        if (min_y < y0) min_y = y0;
        if (max_y >= y0 + h) max_y = y0 + h - 1;
        if (min_x < x0) min_x = x0;
        if (max_x >= x0 + w) max_x = x0 + w - 1;
        for (int y = min_y; y <= max_y; ++y) {
            int dy = y - protect->circle_cy;
            int dy2 = dy * dy;
            uint8_t *row = seed + (y - y0) * w;
            for (int x = min_x; x <= max_x; ++x) {
                int dx = x - protect->circle_cx;
                if (dx * dx + dy2 < r2) row[x - x0] = 255u;
            }
        }
    }
    unsigned nrects = protect->rect_count;
    if (nrects > UI_HEADER_BG_MAX_RECTS) nrects = UI_HEADER_BG_MAX_RECTS;
    for (unsigned i = 0; i < nrects; ++i) {
        int rx0, ry0, rw, rh;
        if (!clip_area(protect->rects[i], x0 + w, y0 + h, &rx0, &ry0, &rw, &rh)) continue;
        if (rx0 < x0) { rw -= (x0 - rx0); rx0 = x0; }
        if (ry0 < y0) { rh -= (y0 - ry0); ry0 = y0; }
        if (rw <= 0 || rh <= 0) continue;
        for (int y = ry0; y < ry0 + rh; ++y) {
            memset(seed + (y - y0) * w + (rx0 - x0), 255, (size_t)rw);
        }
    }
}

static void compute_halo(uint8_t *work_a, uint8_t *work_b, uint8_t *region_bits, int w, int h) {
    // 1. 3x3 膨胀得到贴边护圈 region 并记录到位图。/ 3x3 dilation for tight foreground guard region.
    dilate_h(work_a, work_b, w, h, 1);
    dilate_v(work_b, work_a, w, h, 1);

    size_t count = (size_t)w * (size_t)h;
    memset(region_bits, 0, (count + 7u) / 8u);
    for (size_t i = 0; i < count; ++i) {
        if (work_a[i]) region_bits[i >> 3] |= (uint8_t)(1u << (i & 7u));
    }

    // 2. 适度外扩 1px + 两次盒式模糊（r=2,2，总护边半径约 6px）：保证深色底图上前景字依然清晰，
    // 同时避免旧版 12px 宽白雾把文字旁边的细笔（如 100% 旁的蜻蜓、进度条旁的荷叶）冲淡抹白。
    // Modest 1px extra dilation + two separable box blurs (r=2,2; ~6px total radius): keeps foreground text
    // sharp over dark scenes without the old 12px white fog washing out nearby fine ink details.
    dilate_h(work_a, work_b, w, h, 1);
    dilate_v(work_b, work_a, w, h, 1);
    box_blur_h(work_a, work_b, w, h, 2);
    box_blur_v(work_b, work_a, w, h, 2);
    box_blur_h(work_a, work_b, w, h, 2);
    box_blur_v(work_b, work_a, w, h, 2);
}

void ui_header_bg_pack_gray8(const uint8_t *gray, int width, int height, uint8_t *packed) {
    if (!gray || !packed || width <= 0 || height <= 0) return;
    int stride = (width + 1) / 2;
    for (int y = 0; y < height; ++y) {
        uint8_t *dst = packed + (size_t)y * (size_t)stride;
        if (y >= UI_HEADER_BG_ACTIVE_HEIGHT) {
            memset(dst, 0xFF, (size_t)stride);
            continue;
        }
        const uint8_t *src = gray + (size_t)y * (size_t)width;
        for (int x = 0; x < width; x += 2) {
            // 与锁屏/关机壁纸一致：先经 E0470 浅灰层次补偿曲线再做 4x4 有序抖动，避免实屏浅灰发淡。
            // Match standby/shutdown wallpaper calibration: apply E0470 tone curve + 4x4 Bayer dither before 4-bit packing.
            uint8_t hi = (uint8_t)(ui_image_dither_gray(ui_image_wallpaper_tone(src[x]), x, y) >> 4);
            uint8_t lo = x + 1 < width
                             ? (uint8_t)(ui_image_dither_gray(ui_image_wallpaper_tone(src[x + 1]), x + 1, y) >> 4)
                             : 15u;
            dst[x >> 1] = (uint8_t)((hi << 4) | lo);
        }
    }
}

static uint16_t row_fade_strength(int py, int fade_bottom_y, int fade_px) {
    if (fade_px <= 0 || fade_bottom_y <= 0) return 256u;
    int start_y = fade_bottom_y - fade_px;
    if (py < start_y) return 256u;
    if (py >= fade_bottom_y) return 0u;
    double t = (double)(py - start_y) / (double)fade_px;
    double c = 0.5 * (1.0 + cos(M_PI * t));
    if (fade_px >= 48) c = pow(c, 1.25);
    int s = (int)(c * 256.0 + 0.5);
    if (s < 0) s = 0;
    if (s > 256) s = 256;
    return (uint16_t)s;
}

static inline uint8_t apply_fade_nib(uint8_t bg_nib, uint16_t strength, int px, int py) {
    if (bg_nib >= 15u || strength == 0u) return 15u;
    if (strength >= 256u) return bg_nib;
    static const uint8_t bayer4[4][4] = {
        { 0,  8,  2, 10},
        {12,  4, 14,  6},
        { 3, 11,  1,  9},
        {15,  7, 13,  5},
    };
    unsigned ink = 15u - bg_nib;
    unsigned scaled = ink * (unsigned)strength;
    // 尾部极淡处锁白，避免底缘零星散点。/ Lock tail mist to paper white to prevent isolated bottom dots.
    if (scaled < 48u) return 15u;
    unsigned thr = (unsigned)bayer4[py & 3][px & 3] * 16u + 8u;
    unsigned faded_ink = (scaled + thr) >> 8;
    if (faded_ink > ink) faded_ink = ink;
    return (uint8_t)(15u - faded_ink);
}

void ui_header_bg_composite_packed_fade(
    uint8_t *fg_packed,
    int width,
    int height,
    const uint8_t *bg_packed,
    EpdRect area,
    const ui_header_bg_protect_t *protect,
    int fade_bottom_y,
    int fade_px,
    uint8_t *work_a,
    uint8_t *work_b,
    uint8_t *region_bits
) {
    if (!fg_packed || !bg_packed || !work_a || !work_b || !region_bits || width <= 0 || height <= 0) return;
    int limit_w = width < UI_HEADER_BG_WIDTH ? width : UI_HEADER_BG_WIDTH;
    int limit_h = height < UI_HEADER_BG_ACTIVE_HEIGHT ? height : UI_HEADER_BG_ACTIVE_HEIGHT;
    if (fade_bottom_y > 0 && fade_bottom_y < limit_h) limit_h = fade_bottom_y;
    int x0, y0, w, h;
    if (!clip_area(area, limit_w, limit_h, &x0, &y0, &w, &h)) return;

    int fg_stride = (width + 1) / 2;
    for (int y = 0; y < h; ++y) {
        uint8_t *row = work_a + y * w;
        for (int x = 0; x < w; ++x) {
            row[x] = packed_get(fg_packed, fg_stride, x0 + x, y0 + y) < 15u ? 255u : 0u;
        }
    }
    mark_extra_protection(work_a, x0, y0, w, h, protect);
    compute_halo(work_a, work_b, region_bits, w, h);

    for (int y = 0; y < h; ++y) {
        int py = y0 + y;
        uint16_t strength = row_fade_strength(py, fade_bottom_y, fade_px);
        if (strength == 0u) continue;
        size_t row_idx = (size_t)y * (size_t)w;
        for (int x = 0; x < w; ++x) {
            size_t idx = row_idx + (size_t)x;
            if (region_bits[idx >> 3] & (uint8_t)(1u << (idx & 7u))) continue;
            uint8_t bg = apply_fade_nib(packed_get(bg_packed, PACKED_ROW_BYTES, x0 + x, py), strength, x0 + x, py);
            if (bg >= 15u) continue;
            uint8_t feather = work_a[idx];
            uint8_t prot = (uint8_t)(15u - (((unsigned)(15u - bg) * (unsigned)(255u - feather) + 127u) / 255u));
            uint8_t fg = packed_get(fg_packed, fg_stride, x0 + x, py);
            if (prot < fg) packed_set(fg_packed, fg_stride, x0 + x, py, prot);
        }
    }
}

void ui_header_bg_composite_packed(
    uint8_t *fg_packed,
    int width,
    int height,
    const uint8_t *bg_packed,
    EpdRect area,
    const ui_header_bg_protect_t *protect,
    uint8_t *work_a,
    uint8_t *work_b,
    uint8_t *region_bits
) {
    ui_header_bg_composite_packed_fade(fg_packed, width, height, bg_packed, area, protect, 0, 0,
                                       work_a, work_b, region_bits);
}

#ifndef UI_HEADER_BG_HOST_ONLY

static const char *TAG = "ui_header_bg";

static uint8_t *s_pixels;
static uint8_t *s_work_a;
static uint8_t *s_work_b;
static uint8_t *s_region_bits;
static int s_loaded_term = -1;
static char s_loaded_path[160];
static uint32_t s_loaded_gen;
static int s_last_calendar_term = -2;
static int32_t s_last_local_day = -2;
static uint32_t s_last_poll_gen;

static void free_buffers(void) {
    free(s_pixels);
    free(s_work_a);
    free(s_work_b);
    free(s_region_bits);
    s_pixels = NULL;
    s_work_a = NULL;
    s_work_b = NULL;
    s_region_bits = NULL;
    s_loaded_term = -1;
    s_loaded_path[0] = '\0';
}

static bool ensure_buffers(void) {
    if (!s_pixels) s_pixels = heap_caps_malloc(PACKED_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_work_a) s_work_a = heap_caps_malloc(WORK_PLANE_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_work_b) s_work_b = heap_caps_malloc(WORK_PLANE_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_region_bits) s_region_bits = heap_caps_malloc(REGION_BIT_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_pixels && s_work_a && s_work_b && s_region_bits) return true;
    free_buffers();
    return false;
}

void ui_header_bg_release(void) {
    free_buffers();
    s_loaded_gen = 0;
}

bool ui_header_bg_active(void) {
    return s_pixels != NULL && s_work_a != NULL && s_work_b != NULL &&
           s_region_bits != NULL && s_loaded_path[0] != '\0';
}

int ui_header_bg_loaded_term(void) {
    return ui_header_bg_active() ? s_loaded_term : -1;
}

void ui_header_bg_sync(void) {
    theme_bg_active_detail_t detail = {0};
    bool active = theme_bg_resolve_active_detail(&detail);
    uint32_t gen = theme_bg_asset_generation();
    s_last_poll_gen = gen;
    s_last_calendar_term = theme_bg_current_calendar_term();
    s_last_local_day = theme_bg_current_local_day();

    if (!active || !detail.path[0]) {
        free_buffers();
        s_loaded_gen = gen;
        return;
    }
    int term = strcmp(detail.pack_code, THEME_BG_DEFAULT_PACK) == 0
                   ? theme_bg_term_find_key(detail.item_key)
                   : -1;
    if (ui_header_bg_active() && strcmp(s_loaded_path, detail.path) == 0 && s_loaded_gen == gen) {
        return;
    }

    uint8_t *gray = heap_caps_malloc((size_t)UI_HEADER_BG_WIDTH * UI_HEADER_BG_HEIGHT,
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!gray) {
        ESP_LOGW(TAG, "no PSRAM for header bg decode");
        free_buffers();
        return;
    }

    bool decoded = book_image_file_grayscale(detail.path, true, UI_HEADER_BG_WIDTH, UI_HEADER_BG_HEIGHT, gray);
    if (!decoded) {
        ESP_LOGW(TAG, "decode failed for %s", detail.path);
        free(gray);
        free_buffers();
        s_loaded_gen = gen;
        return;
    }

    if (!ensure_buffers()) {
        free(gray);
        s_loaded_gen = gen;
        return;
    }

    ui_header_bg_pack_gray8(gray, UI_HEADER_BG_WIDTH, UI_HEADER_BG_HEIGHT, s_pixels);
    free(gray);
    s_loaded_term = term;
    snprintf(s_loaded_path, sizeof(s_loaded_path), "%s", detail.path);
    s_loaded_gen = gen;
}

bool ui_header_bg_poll(void) {
    uint32_t gen = theme_bg_asset_generation();
    int cal_term = theme_bg_current_calendar_term();
    int32_t local_day = theme_bg_current_local_day();
    if (gen == s_last_poll_gen && cal_term == s_last_calendar_term && local_day == s_last_local_day) return false;
    char prev_path[160];
    memcpy(prev_path, s_loaded_path, sizeof(prev_path));
    bool prev_active = ui_header_bg_active();
    uint32_t prev_gen = s_loaded_gen;
    ui_header_bg_sync();
    return prev_active != ui_header_bg_active() ||
           strcmp(prev_path, s_loaded_path) != 0 ||
           (ui_header_bg_active() && prev_gen != s_loaded_gen);
}

void ui_header_bg_apply_fade(uint8_t *fb, EpdRect area, const ui_header_bg_protect_t *protect,
                             int fade_bottom_y, int fade_px) {
    if (!fb || !ui_header_bg_active()) return;
    int limit_h = UI_HEADER_BG_ACTIVE_HEIGHT;
    if (fade_bottom_y > 0 && fade_bottom_y < limit_h) limit_h = fade_bottom_y;
    int x0, y0, w, h;
    if (!clip_area(area, UI_HEADER_BG_WIDTH, limit_h, &x0, &y0, &w, &h)) return;

    for (int y = 0; y < h; ++y) {
        int py = y0 + y;
        uint8_t *row = s_work_a + y * w;
        for (int x = 0; x < w; ++x) {
            row[x] = ui_read_pixel(fb, x0 + x, py) < 15u ? 255u : 0u;
        }
    }
    mark_extra_protection(s_work_a, x0, y0, w, h, protect);
    compute_halo(s_work_a, s_work_b, s_region_bits, w, h);

    for (int y = 0; y < h; ++y) {
        int py = y0 + y;
        uint16_t strength = row_fade_strength(py, fade_bottom_y, fade_px);
        if (strength == 0u) continue;
        size_t row_idx = (size_t)y * (size_t)w;
        for (int x = 0; x < w; ++x) {
            size_t idx = row_idx + (size_t)x;
            if (s_region_bits[idx >> 3] & (uint8_t)(1u << (idx & 7u))) continue;
            uint8_t bg = apply_fade_nib(packed_get(s_pixels, PACKED_ROW_BYTES, x0 + x, py), strength, x0 + x, py);
            if (bg >= 15u) continue;
            uint8_t feather = s_work_a[idx];
            uint8_t prot = (uint8_t)(15u - (((unsigned)(15u - bg) * (unsigned)(255u - feather) + 127u) / 255u));
            uint8_t fg = ui_read_pixel(fb, x0 + x, py);
            if (prot < fg) epd_draw_pixel(x0 + x, py, (uint8_t)(prot * 17u), fb);
        }
    }
}

void ui_header_bg_apply(uint8_t *fb, EpdRect area, const ui_header_bg_protect_t *protect) {
    ui_header_bg_apply_fade(fb, area, protect, 0, 0);
}

static bool point_in_rounded_rect(int dx, int dy, int w, int h, int r) {
    if (r <= 0) return true;
    int cx = -1, cy = -1;
    if (dx < r) cx = r;
    else if (dx >= w - r) cx = w - 1 - r;
    if (dy < r) cy = r;
    else if (dy >= h - r) cy = h - 1 - r;
    if (cx < 0 || cy < 0) return true;
    int ox = dx - cx, oy = dy - cy;
    return ox * ox + oy * oy <= r * r;
}

bool ui_header_bg_draw_preview(uint8_t *fb, EpdRect dest, int radius, int fade_px) {
    if (!fb || !ui_header_bg_active() || dest.width <= 0 || dest.height <= 0) return false;
    if (radius * 2 > dest.width) radius = dest.width / 2;
    if (radius * 2 > dest.height) radius = dest.height / 2;
    for (int dy = 0; dy < dest.height; ++dy) {
        int py = dest.y + dy;
        if (py < 0 || py >= UI_LOCK_HEIGHT) continue;
        int sy0 = (dy * UI_HEADER_BG_HEIGHT) / dest.height;
        int sy1 = sy0 + 1 < UI_HEADER_BG_HEIGHT ? sy0 + 1 : sy0;
        uint16_t strength = row_fade_strength(dy, dest.height, fade_px);
        for (int dx = 0; dx < dest.width; ++dx) {
            if (!point_in_rounded_rect(dx, dy, dest.width, dest.height, radius)) continue;
            int px = dest.x + dx;
            if (px < 0 || px >= UI_LOCK_WIDTH) continue;
            int sx0 = (dx * UI_HEADER_BG_WIDTH) / dest.width;
            int sx1 = sx0 + 1 < UI_HEADER_BG_WIDTH ? sx0 + 1 : sx0;
            unsigned avg = (unsigned)packed_get(s_pixels, PACKED_ROW_BYTES, sx0, sy0) +
                           (unsigned)packed_get(s_pixels, PACKED_ROW_BYTES, sx1, sy0) +
                           (unsigned)packed_get(s_pixels, PACKED_ROW_BYTES, sx0, sy1) +
                           (unsigned)packed_get(s_pixels, PACKED_ROW_BYTES, sx1, sy1);
            uint8_t nib = apply_fade_nib((uint8_t)((avg + 2u) >> 2), strength, px, py);
            epd_draw_pixel(px, py, (uint8_t)(nib * 17u), fb);
        }
    }
    return true;
}

#endif
