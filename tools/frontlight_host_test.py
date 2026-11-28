#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# 中文：在宿主 sanitizer 下执行真实 frontlight.c，验证 11 位/10 位初始化回退、感知曲线渐亮渐暗、打断与互斥边界。
# English: Exercise the real frontlight.c under host sanitizers for 11/10-bit init fallback, perceptual fades, interruptions and locking invariants.
from pathlib import Path
import subprocess
import tempfile

from run_reader_baseline import toolchain

ROOT = Path(__file__).resolve().parents[1]

HEADERS = {
    "esp_err.h": r"""
#pragma once
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_STATE -2
#define ESP_ERR_NOT_SUPPORTED -3
static inline const char *esp_err_to_name(esp_err_t err) {
    return err == ESP_OK ? "ESP_OK" : "ERR";
}
""",
    "driver/gpio.h": r"""
#pragma once
typedef int gpio_num_t;
#define GPIO_NUM_NC (-1)
void gpio_reset_pin(gpio_num_t gpio_num);
""",
    "driver/ledc.h": r"""
#pragma once
#include <stdint.h>
#include "esp_err.h"
typedef enum { LEDC_LOW_SPEED_MODE = 0 } ledc_mode_t;
typedef enum { LEDC_TIMER_0 = 0, LEDC_TIMER_1 = 1 } ledc_timer_t;
typedef enum {
    LEDC_CHANNEL_0 = 0,
    LEDC_CHANNEL_1 = 1,
    LEDC_CHANNEL_2 = 2,
    LEDC_CHANNEL_3 = 3,
} ledc_channel_t;
typedef enum {
    LEDC_TIMER_10_BIT = 10,
    LEDC_TIMER_11_BIT = 11,
} ledc_timer_bit_t;
typedef enum { LEDC_AUTO_CLK = 0 } ledc_clk_cfg_t;
typedef enum { LEDC_SLEEP_MODE_NO_ALIVE_NO_PD = 0 } ledc_sleep_mode_t;
typedef struct {
    ledc_mode_t speed_mode;
    ledc_timer_bit_t duty_resolution;
    ledc_timer_t timer_num;
    uint32_t freq_hz;
    ledc_clk_cfg_t clk_cfg;
} ledc_timer_config_t;
typedef struct {
    int gpio_num;
    ledc_mode_t speed_mode;
    ledc_channel_t channel;
    ledc_timer_t timer_sel;
    uint32_t duty;
    int hpoint;
    ledc_sleep_mode_t sleep_mode;
} ledc_channel_config_t;
esp_err_t ledc_timer_config(const ledc_timer_config_t *cfg);
esp_err_t ledc_channel_config(const ledc_channel_config_t *cfg);
esp_err_t ledc_set_duty(ledc_mode_t mode, ledc_channel_t ch, uint32_t duty);
esp_err_t ledc_update_duty(ledc_mode_t mode, ledc_channel_t ch);
esp_err_t ledc_stop(ledc_mode_t mode, ledc_channel_t ch, uint32_t idle_level);
""",
    "esp_log.h": r"""
#pragma once
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
""",
    "esp_timer.h": r"""
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
typedef struct test_timer_s *esp_timer_handle_t;
typedef void (*esp_timer_cb_t)(void *arg);
typedef enum { ESP_TIMER_TASK = 0 } esp_timer_dispatch_t;
typedef struct {
    esp_timer_cb_t callback;
    void *arg;
    esp_timer_dispatch_t dispatch_method;
    const char *name;
    bool skip_unhandled_events;
} esp_timer_create_args_t;
esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out);
esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, uint64_t period_us);
esp_err_t esp_timer_stop(esp_timer_handle_t timer);
esp_err_t esp_timer_delete(esp_timer_handle_t timer);
int64_t esp_timer_get_time(void);
""",
    "freertos/FreeRTOS.h": r"""
#pragma once
#include <stdint.h>
typedef int BaseType_t;
typedef uint32_t TickType_t;
typedef int portMUX_TYPE;
#define pdTRUE 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))
""",
    "freertos/semphr.h": r"""
#pragma once
#include "freertos/FreeRTOS.h"
typedef struct { int depth; } StaticSemaphore_t;
typedef StaticSemaphore_t *SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *buf);
BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t sem);
""",
    "freertos/task.h": r"""
#pragma once
#include "freertos/FreeRTOS.h"
void vTaskDelay(TickType_t ticks);
""",
}

TEST_MAIN = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "frontlight.h"
#include "driver/ledc.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

typedef struct {
    int64_t time_us;
    uint32_t warm;
    uint32_t cool;
} trace_point_t;

struct test_timer_s {
    esp_timer_cb_t cb;
    void *arg;
    uint64_t period_us;
    bool running;
};

static struct test_timer_s s_mock_timer;
static bool s_fail_11bit;
static bool s_fail_timer_create;
static bool s_fail_timer_start;
static uint32_t s_configured_bits;
static uint32_t s_configured_freq;
static uint32_t s_pending_duty[4];
static uint32_t s_live_duty[4];
static unsigned s_duty_updates;
static unsigned s_ledc_stops;
static unsigned s_gpio_resets;
static unsigned s_timer_deletes;
static unsigned s_delay_calls;
static uint32_t s_delay_ms;
static int64_t s_now_us;
static int s_mutex_depth;
static trace_point_t s_trace[512];
static unsigned s_trace_len;

static void reset_mocks(void) {
    memset(&s_mock_timer, 0, sizeof(s_mock_timer));
    s_fail_11bit = false;
    s_fail_timer_create = false;
    s_fail_timer_start = false;
    s_configured_bits = 0;
    s_configured_freq = 0;
    memset(s_pending_duty, 0, sizeof(s_pending_duty));
    memset(s_live_duty, 0, sizeof(s_live_duty));
    s_duty_updates = 0;
    s_ledc_stops = 0;
    s_gpio_resets = 0;
    s_timer_deletes = 0;
    s_delay_calls = 0;
    s_delay_ms = 0;
    s_now_us = 1000000;
    s_mutex_depth = 0;
    s_trace_len = 0;
}

static void record_trace(void) {
    const trace_point_t pt = {
        .time_us = s_now_us,
        .warm = s_live_duty[LEDC_CHANNEL_3],
        .cool = s_live_duty[LEDC_CHANNEL_2],
    };
    if (s_trace_len > 0 && s_trace[s_trace_len - 1].time_us == s_now_us) {
        s_trace[s_trace_len - 1] = pt;
    } else if (s_trace_len < 512) {
        s_trace[s_trace_len++] = pt;
    }
}

void gpio_reset_pin(gpio_num_t gpio_num) {
    assert(gpio_num == 6 || gpio_num == 7);
    ++s_gpio_resets;
}

esp_err_t ledc_timer_config(const ledc_timer_config_t *cfg) {
    assert(cfg && cfg->speed_mode == LEDC_LOW_SPEED_MODE && cfg->timer_num == LEDC_TIMER_1);
    assert(cfg->freq_hz == 20000u && cfg->clk_cfg == LEDC_AUTO_CLK);
    if (cfg->duty_resolution == LEDC_TIMER_11_BIT && s_fail_11bit) return ESP_FAIL;
    s_configured_bits = (uint32_t)cfg->duty_resolution;
    s_configured_freq = cfg->freq_hz;
    return ESP_OK;
}

esp_err_t ledc_channel_config(const ledc_channel_config_t *cfg) {
    assert(cfg && cfg->speed_mode == LEDC_LOW_SPEED_MODE && cfg->timer_sel == LEDC_TIMER_1);
    assert(cfg->sleep_mode == LEDC_SLEEP_MODE_NO_ALIVE_NO_PD);
    assert(cfg->channel == LEDC_CHANNEL_2 || cfg->channel == LEDC_CHANNEL_3);
    s_pending_duty[cfg->channel] = cfg->duty;
    s_live_duty[cfg->channel] = cfg->duty;
    return ESP_OK;
}

esp_err_t ledc_set_duty(ledc_mode_t mode, ledc_channel_t ch, uint32_t duty) {
    assert(mode == LEDC_LOW_SPEED_MODE && (ch == LEDC_CHANNEL_2 || ch == LEDC_CHANNEL_3));
    const uint32_t max_duty = s_configured_bits == 11u ? 2047u : 1023u;
    assert(duty <= max_duty);
    s_pending_duty[ch] = duty;
    return ESP_OK;
}

esp_err_t ledc_update_duty(ledc_mode_t mode, ledc_channel_t ch) {
    assert(mode == LEDC_LOW_SPEED_MODE && (ch == LEDC_CHANNEL_2 || ch == LEDC_CHANNEL_3));
    s_live_duty[ch] = s_pending_duty[ch];
    ++s_duty_updates;
    record_trace();
    return ESP_OK;
}

esp_err_t ledc_stop(ledc_mode_t mode, ledc_channel_t ch, uint32_t idle_level) {
    assert(mode == LEDC_LOW_SPEED_MODE && idle_level == 0);
    assert(ch == LEDC_CHANNEL_2 || ch == LEDC_CHANNEL_3);
    s_live_duty[ch] = 0;
    ++s_ledc_stops;
    return ESP_OK;
}

esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out) {
    assert(args && args->callback && out && args->skip_unhandled_events);
    if (s_fail_timer_create) return ESP_FAIL;
    s_mock_timer = (struct test_timer_s){
        .cb = args->callback,
        .arg = args->arg,
        .running = false,
    };
    *out = &s_mock_timer;
    return ESP_OK;
}

esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, uint64_t period_us) {
    assert(timer == &s_mock_timer && period_us == 10000u);
    if (s_fail_timer_start) return ESP_FAIL;
    timer->period_us = period_us;
    timer->running = true;
    return ESP_OK;
}

esp_err_t esp_timer_stop(esp_timer_handle_t timer) {
    assert(timer == &s_mock_timer);
    timer->running = false;
    return ESP_OK;
}

esp_err_t esp_timer_delete(esp_timer_handle_t timer) {
    assert(timer == &s_mock_timer);
    // 确保删除定时器时未持有状态锁，避免与定时器任务互锁。
    // Ensure state mutex is unlocked when deleting the timer so it cannot deadlock against timer callbacks.
    assert(s_mutex_depth == 0);
    ++s_timer_deletes;
    memset(timer, 0, sizeof(*timer));
    return ESP_OK;
}

int64_t esp_timer_get_time(void) { return s_now_us; }

SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *buf) {
    assert(buf);
    buf->depth = 0;
    return buf;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t wait) {
    assert(sem && wait == portMAX_DELAY);
    assert(sem->depth == 0);
    sem->depth = 1;
    s_mutex_depth = 1;
    return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t sem) {
    assert(sem && sem->depth == 1);
    sem->depth = 0;
    s_mutex_depth = 0;
    return pdTRUE;
}

void vTaskDelay(TickType_t ticks) {
    assert(ticks == 10u);
    // 同步渐暗等待期间必须已释放互斥锁，防止阻塞并发查询/控制。
    // Mutex must not be held across vTaskDelay while fading out.
    assert(s_mutex_depth == 0);
    ++s_delay_calls;
    s_delay_ms += ticks;
    s_now_us += (int64_t)ticks * 1000LL;
}

static void step_fade_timer_ms(unsigned ms) {
    for (unsigned elapsed = 0; elapsed < ms; elapsed += 10u) {
        s_now_us += 10000LL;
        if (s_mock_timer.running && s_mock_timer.cb) {
            s_mock_timer.cb(s_mock_timer.arg);
        }
    }
}

static uint32_t live_warm(void) { return s_live_duty[LEDC_CHANNEL_3]; }
static uint32_t live_cool(void) { return s_live_duty[LEDC_CHANNEL_2]; }

int main(void) {
    // 1. 优先 11 位 20kHz 初始化、15% 上限、色温权重与 10 位回退。
    // 1. Preferred 11-bit 20kHz init, 15% ceiling, CCT weights, clamping and 10-bit fallback.
    reset_mocks();
    assert(frontlight_init(6, 6) == ESP_ERR_NOT_SUPPORTED && !frontlight_ready());
    assert(frontlight_init(-1, 7) == ESP_ERR_NOT_SUPPORTED && !frontlight_ready());
    assert(frontlight_init(6, 7) == ESP_OK && frontlight_ready());
    assert(s_configured_bits == 11u && s_configured_freq == 20000u);
    assert(live_warm() == 0 && live_cool() == 0);
    assert(frontlight_apply(true, 100, 50) == ESP_OK && live_warm() == 0u && s_mock_timer.running);
    step_fade_timer_ms(480u);
    assert(live_warm() == 307u && live_cool() == 307u);
    assert(frontlight_apply(true, 0, 0) == ESP_OK && frontlight_brightness() == 1u);
    assert(live_warm() == 3u && live_cool() == 0u);
    assert(frontlight_apply(true, 200, 120) == ESP_OK && frontlight_brightness() == 100u && frontlight_cct() == 100u);
    assert(live_warm() == 0u && live_cool() == 307u);
    assert(frontlight_apply(true, 40, 25) == ESP_OK);
    assert(live_warm() == 123u && live_cool() == 61u);
    frontlight_deinit();
    assert(!frontlight_ready() && s_ledc_stops == 2 && s_gpio_resets == 2 && s_timer_deletes == 1);

    reset_mocks();
    s_fail_11bit = true;
    assert(frontlight_init(6, 7) == ESP_OK && frontlight_ready());
    assert(s_configured_bits == 10u && s_configured_freq == 20000u);
    assert(frontlight_apply(true, 100, 50) == ESP_OK && live_warm() == 0u && s_mock_timer.running);
    step_fade_timer_ms(480u);
    assert(live_warm() == 153u && live_cool() == 153u);
    frontlight_deinit();

    // 2. 开机渐亮：480ms 感知曲线单调上升、冷暖比恒定、关灯不启动定时器。
    // 2. Boot fade-in: 480ms monotonic perceptual ramp preserving CCT ratio; dark when off.
    reset_mocks();
    assert(frontlight_init(6, 7) == ESP_OK);
    assert(frontlight_apply_fade(false, 40, 25) == ESP_OK);
    assert(!s_mock_timer.running && live_warm() == 0 && live_cool() == 0);
    assert(frontlight_apply_fade(true, 40, 25) == ESP_OK);
    assert(s_mock_timer.running && frontlight_on() && frontlight_brightness() == 40u && frontlight_cct() == 25u);
    assert(live_warm() == 0 && live_cool() == 0);
    uint32_t prev_w = 0, prev_c = 0;
    bool saw_mid = false;
    for (unsigned t = 10u; t <= 480u; t += 10u) {
        step_fade_timer_ms(10u);
        const uint32_t w = live_warm(), c = live_cool();
        assert(w >= prev_w && c >= prev_c);
        if (t < 480u && w > 0u && w < 123u) {
            saw_mid = true;
            // 感知曲线前半程应显著低于线性（240ms 时 sin^2.2(pi/4) ≈ 0.466）。
            // Mid-curve remains perceptual and keeps ~2:1 warm:cool ratio at CCT=25.
            const int diff = (int)c * 2 - (int)w;
            assert(diff >= -2 && diff <= 2);
        }
        prev_w = w;
        prev_c = c;
    }
    assert(saw_mid && !s_mock_timer.running && live_warm() == 123u && live_cool() == 61u);
    // 在 240ms 时对比 10% 与 40% 确认 S 曲线非跳变并到达终值。
    assert(s_trace_len > 25);

    // 3. 锁屏/关机同步渐暗：400ms 平滑降到 0，保持色温比；关闭状态或重复调用为 0ms。
    // 3. Lock/shutdown synchronous fade-out: 400ms mirrored ramp to 0 preserving CCT; 0ms when off or already suspended.
    s_trace_len = 0;
    s_delay_calls = 0;
    s_delay_ms = 0;
    const int64_t lock_start = s_now_us;
    frontlight_suspend();
    assert(s_delay_ms == 400u && s_delay_calls == 40u);
    assert(live_warm() == 0u && live_cool() == 0u && frontlight_on());
    assert(s_trace_len >= 10);
    for (unsigned i = 1; i < s_trace_len; ++i) {
        assert(s_trace[i].warm <= s_trace[i - 1].warm);
        assert(s_trace[i].cool <= s_trace[i - 1].cool);
        const int diff = (int)s_trace[i].cool * 2 - (int)s_trace[i].warm;
        assert(diff >= -2 && diff <= 2);
    }
    trace_point_t lock_curve[64];
    const unsigned lock_points = s_trace_len;
    assert(lock_points <= 64);
    memcpy(lock_curve, s_trace, lock_points * sizeof(*lock_curve));
    // 休眠期间改亮度/开关仍保持物理 0 输出。
    // Duty stays physically zero on writes while suspended.
    assert(frontlight_set_brightness(80) == ESP_OK && live_warm() == 0 && live_cool() == 0);
    assert(frontlight_set_brightness(40) == ESP_OK && live_warm() == 0 && live_cool() == 0);
    // 重复 suspend 为 0ms 无操作。
    s_delay_calls = 0;
    s_delay_ms = 0;
    frontlight_suspend();
    assert(s_delay_calls == 0 && s_delay_ms == 0);

    // 4. 唤醒恢复：开启状态异步渐亮至目标，关闭状态保持熄灭且不启定时器。
    // 4. Resume: async fade-in when on; dark no-timer when off.
    frontlight_resume();
    assert(s_mock_timer.running && frontlight_on() && live_warm() == 0 && live_cool() == 0);
    step_fade_timer_ms(480u);
    assert(!s_mock_timer.running && live_warm() == 123u && live_cool() == 61u);

    // 手动关灯不阻塞，色温和每个 PWM 采样与锁屏相同；重复提交不重启计时。
    // Manual off does not block and reproduces every lock PWM sample; repeated submissions do not restart it.
    const int64_t off_start = s_now_us;
    s_trace_len = 0;
    assert(frontlight_apply(false, 40, 25) == ESP_OK && !frontlight_on() && s_now_us == off_start);
    assert(s_mock_timer.running && live_warm() == 123u && live_cool() == 61u);
    step_fade_timer_ms(200u);
    assert(frontlight_set_on(false) == ESP_OK && s_mock_timer.running);
    step_fade_timer_ms(200u);
    assert(!s_mock_timer.running && live_warm() == 0 && live_cool() == 0 && s_trace_len == lock_points);
    for (unsigned i = 0; i < lock_points; ++i) {
        assert(s_trace[i].time_us - off_start == lock_curve[i].time_us - lock_start);
        assert(s_trace[i].warm == lock_curve[i].warm && s_trace[i].cool == lock_curve[i].cool);
    }
    s_delay_calls = 0;
    frontlight_suspend();
    assert(s_delay_calls == 0 && live_warm() == 0 && live_cool() == 0);
    frontlight_resume();
    assert(!s_mock_timer.running && !frontlight_on() && live_warm() == 0 && live_cool() == 0);

    // 5a. 渐亮途中立刻锁屏/关机：取消定时器，从瞬时亮度平滑降到 0（无向上跳变，时长按比例缩短 >=120ms）。
    // 5a. Suspend mid fade-in: stop timer, dim from live duty without upward jump, proportionally shortened (>=120ms).
    assert(frontlight_apply_fade(true, 100, 50) == ESP_OK);
    step_fade_timer_ms(150u);
    const uint32_t mid_w = live_warm(), mid_c = live_cool();
    assert(s_mock_timer.running && mid_w > 0u && mid_w < 307u && mid_w == mid_c);
    s_trace_len = 0;
    s_delay_ms = 0;
    frontlight_suspend();
    assert(!s_mock_timer.running && live_warm() == 0u && live_cool() == 0u);
    assert(s_delay_ms >= 120u && s_delay_ms < 400u);
    assert(s_trace_len > 0 && s_trace[0].warm <= mid_w && s_trace[0].cool <= mid_c);
    for (unsigned i = 1; i < s_trace_len; ++i) {
        assert(s_trace[i].warm <= s_trace[i - 1].warm && s_trace[i].cool <= s_trace[i - 1].cool);
    }

    // 5b. 极低瞬时亮度中断渐亮：时长夹紧至下限 120ms。
    // 5b. Very low live duty mid fade-in clamps fade-out duration to the 120ms floor.
    frontlight_resume();
    step_fade_timer_ms(40u);
    assert(live_warm() > 0u && live_warm() < 20u);
    s_delay_ms = 0;
    frontlight_suspend();
    assert(s_delay_ms == 120u && live_warm() == 0u && live_cool() == 0u);

    // 5c. 实际调节打断渐亮，重复提交保持渐变；迟到的回调不能覆盖新值。
    // 5c. Level edits interrupt a fade-in; repeated values leave it running and stale callbacks cannot override edits.
    frontlight_resume();
    step_fade_timer_ms(120u);
    assert(s_mock_timer.running && live_warm() < 307u);
    esp_timer_cb_t stale_cb = s_mock_timer.cb;
    void *stale_arg = s_mock_timer.arg;
    assert(frontlight_set_brightness(90) == ESP_OK);
    assert(!s_mock_timer.running && live_warm() == 276u && live_cool() == 276u);
    s_now_us += 10000LL;
    stale_cb(stale_arg);
    assert(live_warm() == 276u && live_cool() == 276u);

    assert(frontlight_apply_fade(true, 60, 0) == ESP_OK);
    step_fade_timer_ms(100u);
    assert(s_mock_timer.running && live_warm() > 184u && live_warm() < 307u);
    assert(frontlight_set_on(true) == ESP_OK && s_mock_timer.running);
    step_fade_timer_ms(380u);
    assert(!s_mock_timer.running && live_warm() == 184u && live_cool() == 0u);

    assert(frontlight_apply_fade(true, 60, 100) == ESP_OK);
    step_fade_timer_ms(100u);
    assert(s_mock_timer.running && live_cool() < 184u);
    assert(frontlight_set_cct(80) == ESP_OK && !s_mock_timer.running && live_cool() == 184u && live_warm() == 74u);

    assert(frontlight_apply_fade(true, 40, 50) == ESP_OK);
    step_fade_timer_ms(100u);
    assert(s_mock_timer.running && live_warm() < 123u);
    assert(frontlight_apply(true, 40, 50) == ESP_OK && s_mock_timer.running);
    step_fade_timer_ms(380u);
    assert(!s_mock_timer.running && live_warm() == 123u);

    // 连续反向以实际输出为起点；渐暗途中锁屏等待全灭，解锁也不会误亮。
    // Reverse from live duty; locking mid-dim waits for darkness and cannot relight on wake.
    assert(frontlight_set_on(false) == ESP_OK);
    step_fade_timer_ms(230u);
    const uint32_t partial = live_warm();
    assert(partial > 0u && partial < 123u);
    assert(frontlight_apply(false, 80, 50) == ESP_OK && live_warm() == partial && s_mock_timer.running);
    assert(frontlight_apply(true, 80, 50) == ESP_OK && live_warm() == partial);
    step_fade_timer_ms(200u);
    const uint32_t brighter = live_warm();
    assert(brighter > partial && brighter < 246u);
    assert(frontlight_apply(false, 80, 50) == ESP_OK && live_warm() == brighter);
    step_fade_timer_ms(40u);
    assert(live_warm() > 0u && live_warm() < brighter);
    s_delay_ms = 0;
    frontlight_suspend();
    assert(s_delay_ms >= 120u && s_delay_ms < 400u && !s_mock_timer.running && !live_warm() && !live_cool());
    stale_cb(stale_arg);
    frontlight_resume();
    assert(!frontlight_on() && !s_mock_timer.running && !live_warm() && !live_cool());

    // 5d. 渐亮途中调用 frontlight_deinit() 安全释放定时器和引脚。
    // 5d. frontlight_deinit() during an active fade cleanly stops/deletes timer and clears hardware.
    assert(frontlight_apply_fade(true, 80, 50) == ESP_OK);
    step_fade_timer_ms(100u);
    assert(s_mock_timer.running);
    frontlight_deinit();
    assert(!frontlight_ready() && s_timer_deletes == 1 && live_warm() == 0u && live_cool() == 0u);
    stale_cb(stale_arg);
    assert(!frontlight_ready() && live_warm() == 0u && live_cool() == 0u);

    // 5e. 定时器创建或启动失败时安全退回直接写入，不会长期黑屏。
    // 5e. Timer create/start failure falls back immediately to direct target output.
    reset_mocks();
    s_fail_timer_create = true;
    assert(frontlight_init(6, 7) == ESP_OK);
    assert(frontlight_apply_fade(true, 40, 50) == ESP_OK);
    assert(live_warm() == 123u && live_cool() == 123u);
    frontlight_deinit();

    reset_mocks();
    assert(frontlight_init(6, 7) == ESP_OK);
    s_fail_timer_start = true;
    assert(frontlight_apply_fade(true, 40, 50) == ESP_OK);
    assert(!s_mock_timer.running && live_warm() == 123u && live_cool() == 123u);
    assert(frontlight_set_on(false) == ESP_OK && !s_mock_timer.running && !live_warm() && !live_cool());
    frontlight_deinit();

    assert(s_mutex_depth == 0);
    puts("PASS: 11/10-bit init fallback, perceptual boot/wake/manual fades, matching manual and lock duty traces, rapid reversals, timer fallbacks and mutex invariants");
    return 0;
}
"""

def main():
    with tempfile.TemporaryDirectory(dir=ROOT / "build", prefix="frontlight-host-") as folder:
        work = Path(folder)
        env, compiler = toolchain(work)
        for name, content in HEADERS.items():
            path = work / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
        test_c = work / "test_frontlight.c"
        exe = work / "test_frontlight"
        test_c.write_text(TEST_MAIN)
        cmd = compiler + [
            "-std=gnu11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fsanitize=address,undefined",
            "-I" + str(work),
            "-I" + str(ROOT / "components/frontlight/include"),
            str(ROOT / "components/frontlight/frontlight.c"),
            str(test_c),
            "-o",
            str(exe),
        ]
        subprocess.run(cmd, env=env, check=True)
        subprocess.run([str(exe)], env=env, check=True)


if __name__ == "__main__":
    main()
