/* 中文：由 BH1098G 提供时钟，S31 以 Philips I2S 从机输出双 32 位槽。/ English: S31 outputs Philips I2S as a slave with two 32-bit slots clocked by the BH1098G. */
#include "audio_output.h"
#include "bt_audio_bh1098.h"
#include "board_hardware.h"
#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>

#define PCM_CHUNK 96u
#define PCM_FADE_FRAMES (AUDIO_OUTPUT_RATE * 120u / 1000u)
static i2s_chan_handle_t s_tx;
static bool s_speaker, s_amp, s_enabled, s_bt;
static _Atomic int s_volume = 60;
static unsigned s_ramp, s_fade_frames;
static _Atomic bool s_fade;

esp_err_t audio_output_open(audio_output_route_t route, const char *address, audio_output_cancel_fn cancel) {
    if (s_tx || s_bt || route > AUDIO_OUTPUT_HEADSET) return ESP_ERR_INVALID_STATE;
    board_audio_pins_t pins;
    if (!board_audio_pins(&pins)) return ESP_ERR_NOT_SUPPORTED;
    esp_err_t error = board_audio_amplifier(false);
    if (error != ESP_OK) return error;
    error = bt_audio_open(route, address, cancel);
    if (error != ESP_OK) return error;
    s_bt = true;
    s_speaker = route == AUDIO_OUTPUT_SPEAKER;
    s_ramp = s_fade_frames = 0;
    atomic_store(&s_fade, false);
    i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_SLAVE);
    channel.dma_desc_num = 4;
    channel.dma_frame_num = 128;
    channel.auto_clear_after_cb = true;
    error = i2s_new_channel(&channel, &s_tx, NULL);
    if (error != ESP_OK) goto fail;
    i2s_std_config_t config = {.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_OUTPUT_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = I2S_GPIO_UNUSED, .bclk = pins.bclk, .ws = pins.ws,
                     .dout = pins.dout, .din = I2S_GPIO_UNUSED}};
    error = i2s_channel_init_std_mode(s_tx, &config);
    if (error == ESP_OK && cancel && cancel()) error = ESP_ERR_INVALID_STATE;
    if (error == ESP_OK) error = i2s_channel_enable(s_tx);
    if (error != ESP_OK) goto fail;
    s_enabled = true;
    return ESP_OK;
fail:
    audio_output_close();
    return error;
}

esp_err_t audio_output_write_pcm(const int16_t *samples, size_t count, audio_output_cancel_fn cancel) {
    if (!s_enabled || (!samples && count)) return ESP_ERR_INVALID_ARG;
    if (cancel && cancel()) return ESP_ERR_INVALID_STATE;
    int32_t stereo[PCM_CHUNK * 2];
    if (s_speaker && !s_amp && count) {
        // 功放静音期间先送约 24 ms 静音。/ Send about 24 ms of silence before enabling the amplifier.
        for (size_t i = 0; i < PCM_CHUNK * 2; ++i) stereo[i] = 0;
        for (unsigned i = 0; i < 4; ++i) {
            if (cancel && cancel()) return ESP_ERR_INVALID_STATE;
            size_t bytes = 0;
            esp_err_t error = i2s_channel_write(s_tx, stereo, sizeof(stereo), &bytes, 60);
            if (error != ESP_OK) return error;
            if (bytes != sizeof(stereo)) return ESP_ERR_TIMEOUT;
        }
        // 写入仅排队 DMA，等静音帧流经 I2S 后再开功放。/ A write queues DMA; let silence clock out before enabling the amplifier.
        vTaskDelay(pdMS_TO_TICKS(24) + 1);
        if (cancel && cancel()) return ESP_ERR_INVALID_STATE;
        esp_err_t error = board_audio_amplifier(true);
        if (error != ESP_OK) return error;
        s_amp = true;
    }
    int volume = atomic_load(&s_volume);
    int gain = volume * volume * 65536 / 10000;
    while (count) {
        if (cancel && cancel()) return ESP_ERR_INVALID_STATE;
        size_t frames = count > PCM_CHUNK ? PCM_CHUNK : count;
        bool fading = atomic_load(&s_fade);
        for (size_t i = 0; i < frames; ++i) {
            if (s_ramp < 256) ++s_ramp;
            int32_t level = gain * (int)s_ramp / 256;
            if (fading) {
                level = level * (int)(PCM_FADE_FRAMES - s_fade_frames) / (int)PCM_FADE_FRAMES;
                if (s_fade_frames < PCM_FADE_FRAMES) ++s_fade_frames;
            }
            int32_t scaled = samples[i] * level;
            stereo[i * 2] = stereo[i * 2 + 1] = scaled;
        }
        size_t bytes = 0, required = frames * 2 * sizeof(stereo[0]);
        esp_err_t error = i2s_channel_write(s_tx, stereo, required, &bytes, 60);
        if (error != ESP_OK) return error;
        if (bytes != required) return ESP_ERR_TIMEOUT;
        count -= frames;
        samples += frames;
    }
    return ESP_OK;
}

esp_err_t audio_output_scan(bt_audio_device_t *devices, size_t capacity, size_t *count, audio_output_cancel_fn cancel) {
    if (!count || s_tx || s_bt) return ESP_ERR_INVALID_STATE;
    *count = 0;
    esp_err_t error = bt_audio_open(AUDIO_OUTPUT_HEADSET, NULL, cancel);
    if (error == ESP_OK) {
        error = bt_audio_scan(devices, capacity, count, cancel);
        bt_audio_close();
    }
    return error;
}

esp_err_t audio_output_select(const char *address, audio_output_cancel_fn cancel) {
    if (!address || s_tx || s_bt) return ESP_ERR_INVALID_STATE;
    esp_err_t error = bt_audio_open(*address ? AUDIO_OUTPUT_HEADSET : AUDIO_OUTPUT_SPEAKER, address, cancel);
    if (error == ESP_OK) bt_audio_close();
    return error;
}

esp_err_t audio_output_drain(audio_output_cancel_fn cancel) {
    static const int16_t silence[128] = {0};
    for (unsigned i = 0; i < 4; ++i) {
        esp_err_t error = audio_output_write_pcm(silence, 128, cancel);
        if (error != ESP_OK) return error;
    }
    return ESP_OK;
}

void audio_output_fade(void) { atomic_store(&s_fade, true); }

void audio_output_volume(int percent) {
    atomic_store(&s_volume, percent < 0 ? 0 : percent > 100 ? 100 : percent);
}
int audio_output_get_volume(void) { return atomic_load(&s_volume); }

void audio_output_close(void) {
    if (s_amp) {
        (void)board_audio_amplifier(false);
        vTaskDelay(pdMS_TO_TICKS(10) + 1);
    }
    s_amp = false;
    if (s_enabled) i2s_channel_disable(s_tx);
    s_enabled = false;
    if (s_tx) i2s_del_channel(s_tx);
    s_tx = NULL;
    if (s_bt) bt_audio_close();
    s_bt = false;
}
