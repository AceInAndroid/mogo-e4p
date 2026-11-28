/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：前光双路 PWM 实现。色温只改变两路权重，亮度是较强一路的目标占空比；
 * 50% 即原厂「冷暖同开」，因此向中间调色温时总输出会上升；各通道受 PWM 满量程
 * 的 15% 上限限制。优先使用 11 位分辨率（失败回退 10 位）以细化低亮度渐变，
 * 开机与唤醒通过定时器异步渐亮，锁屏与关机前同步渐暗至全灭。
 *
 * English: Dual-channel frontlight implementation. CCT only redistributes the two
 * channel weights while brightness is the stronger channel's target duty; 50% is
 * the vendor's "both on" state, so total output rises toward the middle. That duty
 * is then scaled by the output ceiling of 15% of full-scale PWM duty. Prefers
 * 11-bit PWM resolution (falling back to 10-bit) for finer low-level fades,
 * ramping up asynchronously on boot/wake and fading down before sleep/power-off.
 *
 * 冻结：不写 EPD 电源、VCOM 或面板时序；只用 LEDC。
 * Frozen: never touch EPD power, VCOM or panel timing; LEDC only.
 */
#include "frontlight.h"

#include <stddef.h>

#include "driver/ledc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define TAG "frontlight"

// 避开 pwm_audio 的 timer 0 / channel 0-1；S31 没有蜂鸣器，但保留余量。
// Avoid pwm_audio's timer 0 / channels 0-1; the S31 board has no buzzer but keep the margin.
#define FRONTLIGHT_LEDC_MODE LEDC_LOW_SPEED_MODE
#define FRONTLIGHT_LEDC_TIMER LEDC_TIMER_1
#define FRONTLIGHT_CH_COOL LEDC_CHANNEL_2
#define FRONTLIGHT_CH_WARM LEDC_CHANNEL_3

#define FRONTLIGHT_LEDC_RES_PREFERRED LEDC_TIMER_11_BIT
#define FRONTLIGHT_DUTY_MAX_11BIT 2047u
#define FRONTLIGHT_LEDC_RES_FALLBACK LEDC_TIMER_10_BIT
#define FRONTLIGHT_DUTY_MAX_10BIT 1023u
#define FRONTLIGHT_PWM_HZ 20000u

#define FRONTLIGHT_FADE_IN_MS 480u
#define FRONTLIGHT_FADE_OUT_MS 400u
#define FRONTLIGHT_FADE_OUT_MIN_MS 120u
#define FRONTLIGHT_FADE_TICK_MS 10u
#define FRONTLIGHT_FADE_Q15_ONE 32768u

// Q15 感知渐变查表：round(32768 * sin(pi/2 * u)^2.2)，u = i / 64。
// Q15 perceptual fade LUT: round(32768 * sin(pi/2 * u)^2.2) for u = i / 64.
static const uint16_t k_fade_lut[65] = {
    0u,     9u,     43u,    105u,   198u,   323u,   481u,   673u,
    899u,   1161u,  1458u,  1790u,  2156u,  2557u,  2992u,  3460u,
    3960u,  4492u,  5054u,  5645u,  6265u,  6911u,  7582u,  8276u,
    8992u,  9729u,  10484u, 11255u, 12040u, 12838u, 13647u, 14464u,
    15287u, 16114u, 16943u, 17772u, 18598u, 19419u, 20234u, 21039u,
    21833u, 22614u, 23379u, 24126u, 24854u, 25560u, 26243u, 26900u,
    27530u, 28131u, 28701u, 29239u, 29744u, 30213u, 30646u, 31042u,
    31399u, 31716u, 31993u, 32228u, 32422u, 32573u, 32681u, 32746u,
    32768u,
};

static struct {
    bool ready;
    bool on;
    bool suspended;
    bool suspended_on;
    bool fade_active;
    uint8_t brightness;
    uint8_t cct;
    gpio_num_t cool_gpio;
    gpio_num_t warm_gpio;
    uint32_t duty_max;
    uint32_t cur_warm;
    uint32_t cur_cool;
    uint32_t fade_from_warm;
    uint32_t fade_from_cool;
    uint32_t fade_to_warm;
    uint32_t fade_to_cool;
    uint32_t fade_gen;
    int64_t fade_start_us;
    int64_t fade_duration_us;
} s_frontlight = {
    .brightness = 40,
    .cct = FRONTLIGHT_CCT_NEUTRAL,
    .duty_max = FRONTLIGHT_DUTY_MAX_11BIT,
};

static esp_timer_handle_t s_timer;
static StaticSemaphore_t s_lock_buf;
static SemaphoreHandle_t s_lock;
static portMUX_TYPE s_lock_init_spin = portMUX_INITIALIZER_UNLOCKED;

static void ensure_lock(void) {
    if (s_lock == NULL) {
        portENTER_CRITICAL(&s_lock_init_spin);
        if (s_lock == NULL) {
            s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
        }
        portEXIT_CRITICAL(&s_lock_init_spin);
    }
}

static void lock_state(void) {
    ensure_lock();
    if (s_lock != NULL) (void)xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock_state(void) {
    if (s_lock != NULL) (void)xSemaphoreGive(s_lock);
}

static uint8_t clamp_u8(uint8_t value, uint8_t lo, uint8_t hi) {
    return value < lo ? lo : value > hi ? hi : value;
}

// 色温权重：两端单路 100%，中间两路各 100%。/ CCT weights: one channel at 100% at the ends, both at 100% in the middle.
static void cct_weights(uint8_t cct, uint32_t* warm, uint32_t* cool) {
    *warm = cct <= FRONTLIGHT_CCT_NEUTRAL ? 100u : (uint32_t)(100 - cct) * 2u;
    *cool = cct >= FRONTLIGHT_CCT_NEUTRAL ? 100u : (uint32_t)cct * 2u;
}

// 按亮度、通道权重与上限计算占空比，仅在最后取整。
// Scale duty by brightness, channel weight and the ceiling, rounding only at the end.
static uint32_t scale_duty(uint32_t duty_max, uint8_t brightness, uint32_t weight) {
    return (duty_max * (uint32_t)brightness * weight *
                FRONTLIGHT_OUTPUT_CEILING_PERCENT + 500000u) / 1000000u;
}

static void target_duties_locked(uint32_t* warm, uint32_t* cool) {
    if (!s_frontlight.on || s_frontlight.suspended) {
        *warm = 0u;
        *cool = 0u;
        return;
    }
    uint32_t warm_weight = 0u, cool_weight = 0u;
    cct_weights(s_frontlight.cct, &warm_weight, &cool_weight);
    *warm = scale_duty(s_frontlight.duty_max, s_frontlight.brightness, warm_weight);
    *cool = scale_duty(s_frontlight.duty_max, s_frontlight.brightness, cool_weight);
}

// 线性插值 65 点 Q15 查找表；渐亮走正向 sin^2.2，渐暗走镜像 cos^2.2。
// Linearly interpolate the 65-point Q15 LUT; rising uses sin^2.2 and falling mirrors it as cos^2.2.
static uint32_t frontlight_fade_curve_q15(int64_t elapsed_us, int64_t duration_us, bool rising) {
    if (duration_us <= 0 || elapsed_us >= duration_us) {
        return rising ? FRONTLIGHT_FADE_Q15_ONE : 0u;
    }
    if (elapsed_us <= 0) {
        return rising ? 0u : FRONTLIGHT_FADE_Q15_ONE;
    }
    const uint64_t pos_us = rising
        ? (uint64_t)elapsed_us
        : (uint64_t)(duration_us - elapsed_us);
    const uint64_t scaled = (pos_us * (64ULL << 8)) / (uint64_t)duration_us;
    uint32_t idx = (uint32_t)(scaled >> 8);
    uint32_t frac = (uint32_t)(scaled & 0xffu);
    if (idx >= 64u) {
        idx = 64u;
        frac = 0u;
    }
    const uint32_t a = k_fade_lut[idx];
    const uint32_t b = (idx < 64u) ? k_fade_lut[idx + 1u] : a;
    return a + (((b - a) * frac + 128u) >> 8);
}

static uint32_t frontlight_fade_eval(uint32_t start, uint32_t target, uint32_t scale_q15, bool rising) {
    if (rising) {
        if (target >= start) {
            return start + (((target - start) * scale_q15 + 16384u) >> 15);
        }
        return start - (((start - target) * scale_q15 + 16384u) >> 15);
    }
    return (start * scale_q15 + 16384u) >> 15;
}

static uint32_t frontlight_fade_out_duration_ms(uint32_t cur_warm, uint32_t cur_cool,
                                                uint32_t target_warm, uint32_t target_cool) {
    const uint32_t cur_max = cur_warm > cur_cool ? cur_warm : cur_cool;
    if (cur_max == 0u) return 0u;
    const uint32_t target_max = target_warm > target_cool ? target_warm : target_cool;
    if (target_max == 0u || cur_max >= target_max) return FRONTLIGHT_FADE_OUT_MS;
    uint32_t ms = (FRONTLIGHT_FADE_OUT_MS * cur_max + target_max / 2u) / target_max;
    if (ms < FRONTLIGHT_FADE_OUT_MIN_MS) ms = FRONTLIGHT_FADE_OUT_MIN_MS;
    if (ms > FRONTLIGHT_FADE_OUT_MS) ms = FRONTLIGHT_FADE_OUT_MS;
    return ms;
}

static esp_err_t write_hw_duty_locked(uint32_t warm, uint32_t cool, bool force) {
    if (!s_frontlight.ready) return ESP_ERR_INVALID_STATE;
    esp_err_t err = ESP_OK;
    if (force || warm != s_frontlight.cur_warm) {
        err = ledc_set_duty(FRONTLIGHT_LEDC_MODE, FRONTLIGHT_CH_WARM, warm);
        if (err == ESP_OK) err = ledc_update_duty(FRONTLIGHT_LEDC_MODE, FRONTLIGHT_CH_WARM);
        if (err == ESP_OK) s_frontlight.cur_warm = warm;
    }
    if (err == ESP_OK && (force || cool != s_frontlight.cur_cool)) {
        err = ledc_set_duty(FRONTLIGHT_LEDC_MODE, FRONTLIGHT_CH_COOL, cool);
        if (err == ESP_OK) err = ledc_update_duty(FRONTLIGHT_LEDC_MODE, FRONTLIGHT_CH_COOL);
        if (err == ESP_OK) s_frontlight.cur_cool = cool;
    }
    return err;
}

static esp_err_t write_output_locked(bool force) {
    if (!s_frontlight.ready) return ESP_ERR_INVALID_STATE;
    uint32_t warm = 0u, cool = 0u;
    target_duties_locked(&warm, &cool);
    return write_hw_duty_locked(warm, cool, force);
}

static void stop_fade_locked(void) {
    s_frontlight.fade_active = false;
    ++s_frontlight.fade_gen;
    if (s_timer != NULL) (void)esp_timer_stop(s_timer);
}

static void on_fade_timer(void* arg) {
    (void)arg;
    lock_state();
    if (!s_frontlight.ready || !s_frontlight.fade_active || s_frontlight.suspended) {
        unlock_state();
        return;
    }
    const int64_t elapsed_us = esp_timer_get_time() - s_frontlight.fade_start_us;
    if (elapsed_us >= s_frontlight.fade_duration_us) {
        (void)write_hw_duty_locked(s_frontlight.fade_to_warm, s_frontlight.fade_to_cool, false);
        s_frontlight.fade_active = false;
        if (s_timer != NULL) (void)esp_timer_stop(s_timer);
        unlock_state();
        return;
    }
    const uint32_t scale = frontlight_fade_curve_q15(elapsed_us, s_frontlight.fade_duration_us, true);
    const uint32_t warm = frontlight_fade_eval(s_frontlight.fade_from_warm, s_frontlight.fade_to_warm, scale, true);
    const uint32_t cool = frontlight_fade_eval(s_frontlight.fade_from_cool, s_frontlight.fade_to_cool, scale, true);
    (void)write_hw_duty_locked(warm, cool, false);
    unlock_state();
}

static esp_err_t start_fade_in_locked(uint32_t target_warm, uint32_t target_cool) {
    stop_fade_locked();
    if (target_warm == 0u && target_cool == 0u) {
        return write_hw_duty_locked(0u, 0u, false);
    }
    if (s_frontlight.cur_warm == target_warm && s_frontlight.cur_cool == target_cool) {
        return ESP_OK;
    }
    if (s_timer == NULL) {
        return write_hw_duty_locked(target_warm, target_cool, true);
    }
    s_frontlight.fade_from_warm = s_frontlight.cur_warm;
    s_frontlight.fade_from_cool = s_frontlight.cur_cool;
    s_frontlight.fade_to_warm = target_warm;
    s_frontlight.fade_to_cool = target_cool;
    s_frontlight.fade_start_us = esp_timer_get_time();
    s_frontlight.fade_duration_us = (int64_t)FRONTLIGHT_FADE_IN_MS * 1000LL;
    s_frontlight.fade_active = true;
    ++s_frontlight.fade_gen;
    esp_err_t err = esp_timer_start_periodic(s_timer, (uint64_t)FRONTLIGHT_FADE_TICK_MS * 1000ULL);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "fade timer start failed: %s", esp_err_to_name(err));
        s_frontlight.fade_active = false;
        return write_hw_duty_locked(target_warm, target_cool, true);
    }
    return ESP_OK;
}

esp_err_t frontlight_init(gpio_num_t cool_gpio, gpio_num_t warm_gpio) {
    lock_state();
    if (s_frontlight.ready) {
        unlock_state();
        return ESP_OK;
    }
    if (cool_gpio == GPIO_NUM_NC || warm_gpio == GPIO_NUM_NC || cool_gpio == warm_gpio) {
        ESP_LOGI(TAG, "no frontlight on this board");
        unlock_state();
        return ESP_ERR_NOT_SUPPORTED;
    }

    ledc_timer_config_t timer = {
        .speed_mode = FRONTLIGHT_LEDC_MODE,
        .duty_resolution = FRONTLIGHT_LEDC_RES_PREFERRED,
        .timer_num = FRONTLIGHT_LEDC_TIMER,
        .freq_hz = FRONTLIGHT_PWM_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    uint32_t res_bits = 11u;
    uint32_t duty_max = FRONTLIGHT_DUTY_MAX_11BIT;
    esp_err_t err = ledc_timer_config(&timer);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ledc 11-bit init failed (%s), falling back to 10-bit", esp_err_to_name(err));
        timer.duty_resolution = FRONTLIGHT_LEDC_RES_FALLBACK;
        res_bits = 10u;
        duty_max = FRONTLIGHT_DUTY_MAX_10BIT;
        err = ledc_timer_config(&timer);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ledc timer: %s", esp_err_to_name(err));
        unlock_state();
        return err;
    }

    const ledc_channel_config_t channel = {
        .gpio_num = cool_gpio,
        .speed_mode = FRONTLIGHT_LEDC_MODE,
        .channel = FRONTLIGHT_CH_COOL,
        .timer_sel = FRONTLIGHT_LEDC_TIMER,
        .duty = 0,
        .hpoint = 0,
        .sleep_mode = LEDC_SLEEP_MODE_NO_ALIVE_NO_PD,
    };
    err = ledc_channel_config(&channel);
    if (err == ESP_OK) {
        ledc_channel_config_t warm = channel;
        warm.gpio_num = warm_gpio;
        warm.channel = FRONTLIGHT_CH_WARM;
        err = ledc_channel_config(&warm);
        if (err != ESP_OK) (void)ledc_stop(FRONTLIGHT_LEDC_MODE, FRONTLIGHT_CH_COOL, 0);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ledc channel: %s", esp_err_to_name(err));
        unlock_state();
        return err;
    }

    if (s_timer == NULL) {
        const esp_timer_create_args_t args = {
            .callback = on_fade_timer,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "frontlight_fade",
            .skip_unhandled_events = true,
        };
        const esp_err_t timer_err = esp_timer_create(&args, &s_timer);
        if (timer_err != ESP_OK) {
            ESP_LOGW(TAG, "fade timer create failed: %s", esp_err_to_name(timer_err));
            s_timer = NULL;
        }
    }

    s_frontlight.cool_gpio = cool_gpio;
    s_frontlight.warm_gpio = warm_gpio;
    s_frontlight.duty_max = duty_max;
    s_frontlight.cur_warm = 0u;
    s_frontlight.cur_cool = 0u;
    s_frontlight.suspended = false;
    s_frontlight.suspended_on = false;
    s_frontlight.fade_active = false;
    s_frontlight.ready = true;
    ESP_LOGI(TAG, "init cool=%d warm=%d freq=%u bits=%u", (int)cool_gpio, (int)warm_gpio,
             (unsigned)FRONTLIGHT_PWM_HZ, (unsigned)res_bits);
    (void)res_bits;
    err = write_output_locked(true);
    unlock_state();
    return err;
}

void frontlight_deinit(void) {
    lock_state();
    if (!s_frontlight.ready) {
        unlock_state();
        return;
    }
    stop_fade_locked();
    s_frontlight.on = false;
    s_frontlight.suspended = false;
    s_frontlight.suspended_on = false;
    (void)write_output_locked(true);
    (void)ledc_stop(FRONTLIGHT_LEDC_MODE, FRONTLIGHT_CH_COOL, 0);
    (void)ledc_stop(FRONTLIGHT_LEDC_MODE, FRONTLIGHT_CH_WARM, 0);
    gpio_reset_pin(s_frontlight.cool_gpio);
    gpio_reset_pin(s_frontlight.warm_gpio);
    s_frontlight.ready = false;
    esp_timer_handle_t timer = s_timer;
    s_timer = NULL;
    // 在解锁后删除定时器，避免与 ESP_TIMER_TASK 回调抢锁死锁。
    // Delete the timer after unlocking to avoid deadlocking against ESP_TIMER_TASK callbacks.
    unlock_state();
    if (timer != NULL) (void)esp_timer_delete(timer);
}

bool frontlight_ready(void) {
    lock_state();
    const bool ready = s_frontlight.ready;
    unlock_state();
    return ready;
}

esp_err_t frontlight_apply(bool on, uint8_t brightness, uint8_t cct) {
    lock_state();
    s_frontlight.on = on;
    s_frontlight.brightness = clamp_u8(brightness, FRONTLIGHT_BRIGHTNESS_MIN,
                                       FRONTLIGHT_BRIGHTNESS_MAX);
    s_frontlight.cct = clamp_u8(cct, FRONTLIGHT_CCT_WARM, FRONTLIGHT_CCT_COOL);
    stop_fade_locked();
    if (!s_frontlight.ready) {
        unlock_state();
        return ESP_ERR_NOT_SUPPORTED;
    }
    const esp_err_t err = write_output_locked(false);
    unlock_state();
    return err;
}

esp_err_t frontlight_apply_fade(bool on, uint8_t brightness, uint8_t cct) {
    lock_state();
    s_frontlight.on = on;
    s_frontlight.brightness = clamp_u8(brightness, FRONTLIGHT_BRIGHTNESS_MIN,
                                       FRONTLIGHT_BRIGHTNESS_MAX);
    s_frontlight.cct = clamp_u8(cct, FRONTLIGHT_CCT_WARM, FRONTLIGHT_CCT_COOL);
    if (!s_frontlight.ready) {
        stop_fade_locked();
        unlock_state();
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (s_frontlight.suspended || !s_frontlight.on) {
        stop_fade_locked();
        const esp_err_t err = write_output_locked(false);
        unlock_state();
        return err;
    }
    uint32_t target_warm = 0u, target_cool = 0u;
    target_duties_locked(&target_warm, &target_cool);
    const esp_err_t err = start_fade_in_locked(target_warm, target_cool);
    unlock_state();
    return err;
}

esp_err_t frontlight_set_on(bool on) {
    lock_state();
    if (s_frontlight.on == on && !s_frontlight.fade_active) {
        unlock_state();
        return ESP_OK;
    }
    s_frontlight.on = on;
    stop_fade_locked();
    const esp_err_t err = s_frontlight.ready ? write_output_locked(false) : ESP_ERR_NOT_SUPPORTED;
    unlock_state();
    return err;
}

esp_err_t frontlight_set_brightness(uint8_t percent) {
    percent = clamp_u8(percent, FRONTLIGHT_BRIGHTNESS_MIN, FRONTLIGHT_BRIGHTNESS_MAX);
    lock_state();
    if (s_frontlight.brightness == percent && !s_frontlight.fade_active) {
        unlock_state();
        return ESP_OK;
    }
    s_frontlight.brightness = percent;
    stop_fade_locked();
    const esp_err_t err = s_frontlight.ready ? write_output_locked(false) : ESP_ERR_NOT_SUPPORTED;
    unlock_state();
    return err;
}

esp_err_t frontlight_set_cct(uint8_t percent) {
    percent = clamp_u8(percent, FRONTLIGHT_CCT_WARM, FRONTLIGHT_CCT_COOL);
    lock_state();
    if (s_frontlight.cct == percent && !s_frontlight.fade_active) {
        unlock_state();
        return ESP_OK;
    }
    s_frontlight.cct = percent;
    stop_fade_locked();
    const esp_err_t err = s_frontlight.ready ? write_output_locked(false) : ESP_ERR_NOT_SUPPORTED;
    unlock_state();
    return err;
}

bool frontlight_on(void) {
    lock_state();
    const bool on = s_frontlight.on;
    unlock_state();
    return on;
}

uint8_t frontlight_brightness(void) {
    lock_state();
    const uint8_t bri = s_frontlight.brightness;
    unlock_state();
    return bri;
}

uint8_t frontlight_cct(void) {
    lock_state();
    const uint8_t cct = s_frontlight.cct;
    unlock_state();
    return cct;
}

void frontlight_suspend(void) {
    lock_state();
    if (!s_frontlight.ready || s_frontlight.suspended) {
        unlock_state();
        return;
    }
    stop_fade_locked();
    uint32_t target_warm = 0u, target_cool = 0u;
    target_duties_locked(&target_warm, &target_cool);
    s_frontlight.suspended_on = s_frontlight.on;
    s_frontlight.suspended = true;
    const uint32_t start_warm = s_frontlight.cur_warm;
    const uint32_t start_cool = s_frontlight.cur_cool;
    const uint32_t gen = s_frontlight.fade_gen;
    const uint32_t duration_ms = frontlight_fade_out_duration_ms(
        start_warm, start_cool, target_warm, target_cool);
    if (duration_ms == 0u) {
        (void)write_hw_duty_locked(0u, 0u, false);
        unlock_state();
        return;
    }
    unlock_state();

    const int64_t t0 = esp_timer_get_time();
    const int64_t duration_us = (int64_t)duration_ms * 1000LL;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(FRONTLIGHT_FADE_TICK_MS));
        const int64_t elapsed_us = esp_timer_get_time() - t0;
        const uint32_t scale = frontlight_fade_curve_q15(elapsed_us, duration_us, false);
        const uint32_t warm = frontlight_fade_eval(start_warm, 0u, scale, false);
        const uint32_t cool = frontlight_fade_eval(start_cool, 0u, scale, false);
        lock_state();
        if (!s_frontlight.ready || !s_frontlight.suspended || s_frontlight.fade_gen != gen) {
            unlock_state();
            return;
        }
        (void)write_hw_duty_locked(warm, cool, false);
        unlock_state();
        if (elapsed_us >= duration_us) break;
    }
    lock_state();
    if (s_frontlight.ready && s_frontlight.suspended && s_frontlight.fade_gen == gen) {
        (void)write_hw_duty_locked(0u, 0u, false);
    }
    unlock_state();
}

void frontlight_resume(void) {
    lock_state();
    if (!s_frontlight.ready || !s_frontlight.suspended) {
        unlock_state();
        return;
    }
    s_frontlight.suspended = false;
    s_frontlight.on = s_frontlight.suspended_on;
    if (!s_frontlight.on) {
        stop_fade_locked();
        (void)write_output_locked(false);
        unlock_state();
        return;
    }
    uint32_t target_warm = 0u, target_cool = 0u;
    target_duties_locked(&target_warm, &target_cool);
    (void)start_fade_in_locked(target_warm, target_cool);
    unlock_state();
}
