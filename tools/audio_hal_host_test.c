/* SPDX-License-Identifier: Apache-2.0 */
#include "audio_output.h"
#include "board_hardware.h"
#include "driver/i2s_std.h"
#include "driver/uart.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct i2s_channel { bool allocated, initialized, enabled; };
static struct i2s_channel channel;
static bool uart_open, amp;
static unsigned now_ms, cancelled_at, muted_at, writes, initial_silent_frames, mode_commands;
static int32_t last_sample;
static int fail_init, fail_enable, short_write, mode_errors;
static const char *pending, *connect_reply, *scan_reply;
static bool played;

static void clean(void) {
    assert(!channel.allocated && !channel.enabled && !uart_open && !amp);
}

static void reset(void) {
    clean();
    now_ms = cancelled_at = muted_at = writes = initial_silent_frames = mode_commands = 0;
    last_sample = 0;
    fail_init = fail_enable = short_write = mode_errors = 0;
    played = false;
    connect_reply = "CONNECTING\r\nCONNECT SUCCESS\r\n";
    scan_reply = "INQUIRING START\r\nAT+BT:001122AABBCCFirst\r\nAT+BT:001122aabbccDuplicate\r\n"
                 "AT+BT:001122AABBCDSecond\r\nAT+BT:001122AABBCELimit\r\nINQ COMPLETE\r\n";
}

int64_t esp_timer_get_time(void) { return (int64_t)now_ms * 1000; }
void vTaskDelay(unsigned ms) { now_ms += ms; }
static bool cancelled(void) { return cancelled_at && now_ms >= cancelled_at; }

bool board_audio_pins(board_audio_pins_t *pins) {
    *pins = (board_audio_pins_t){42, 43, 44, 39, 38};
    return true;
}

esp_err_t board_audio_amplifier(bool enabled) {
    if (enabled) {
        assert(channel.enabled && initial_silent_frames >= 320);
        assert(now_ms >= muted_at + 20);
    } else {
        muted_at = now_ms;
    }
    amp = enabled;
    return ESP_OK;
}

esp_err_t i2s_new_channel(const i2s_chan_config_t *config, i2s_chan_handle_t *tx, i2s_chan_handle_t *rx) {
    assert(!channel.allocated && uart_open && !amp && !rx);
    assert(config->id == I2S_NUM_AUTO && config->role == I2S_ROLE_SLAVE);
    assert(config->dma_desc_num == 4 && config->dma_frame_num == 128 && config->auto_clear_after_cb);
    channel.allocated = true;
    *tx = &channel;
    return ESP_OK;
}

esp_err_t i2s_channel_init_std_mode(i2s_chan_handle_t tx, const i2s_std_config_t *config) {
    assert(tx == &channel && !channel.enabled && !channel.initialized);
    assert(config->clk_cfg.sample_rate_hz == 16000);
    assert(config->slot_cfg.data_bit_width == 32 && config->slot_cfg.slot_mode == 2 && config->slot_cfg.bit_shift);
    assert(config->gpio_cfg.bclk == 42 && config->gpio_cfg.ws == 43 && config->gpio_cfg.dout == 44);
    assert(config->gpio_cfg.mclk == I2S_GPIO_UNUSED && config->gpio_cfg.din == I2S_GPIO_UNUSED);
    if (fail_init) return ESP_FAIL;
    channel.initialized = true;
    return ESP_OK;
}

esp_err_t i2s_channel_enable(i2s_chan_handle_t tx) {
    assert(tx == &channel && channel.initialized && !channel.enabled);
    if (fail_enable) return ESP_FAIL;
    channel.enabled = true;
    return ESP_OK;
}

esp_err_t i2s_channel_write(i2s_chan_handle_t tx, const void *buffer, size_t len, size_t *written, uint32_t timeout) {
    assert(tx == &channel && channel.enabled && uart_open && timeout == 60);
    assert(len && len <= 96 * 2 * sizeof(int32_t) && len % (2 * sizeof(int32_t)) == 0);
    const int32_t *samples = buffer;
    ++writes;
    for (size_t i = 0; i < len / sizeof(*samples); i += 2) {
        assert(samples[i] == samples[i + 1]);
        last_sample = samples[i];
        played |= last_sample != 0 && amp;
        if (!amp && last_sample == 0) ++initial_silent_frames;
    }
    *written = short_write ? 0 : len;
    return ESP_OK;
}

esp_err_t i2s_channel_disable(i2s_chan_handle_t tx) {
    assert(tx == &channel && channel.enabled && !amp);
    if (played) assert(now_ms >= muted_at + 10);
    channel.enabled = false;
    return ESP_OK;
}

esp_err_t i2s_del_channel(i2s_chan_handle_t tx) {
    assert(tx == &channel && channel.allocated && !channel.enabled && uart_open);
    channel = (struct i2s_channel){0};
    return ESP_OK;
}

esp_err_t uart_driver_install(int port, int rx, int tx, int queue, void *events, int flags) {
    assert(port == UART_NUM_1 && rx == 512 && !tx && !queue && !events && !flags && !uart_open);
    uart_open = true;
    return ESP_OK;
}

esp_err_t uart_param_config(int port, const uart_config_t *cfg) {
    assert(port == UART_NUM_1 && uart_open && cfg->baud_rate == 115200);
    assert(cfg->data_bits == UART_DATA_8_BITS && cfg->stop_bits == UART_STOP_BITS_1);
    assert(cfg->parity == UART_PARITY_DISABLE && cfg->flow_ctrl == UART_HW_FLOWCTRL_DISABLE);
    return ESP_OK;
}

esp_err_t uart_set_pin(int port, int tx, int rx, int rts, int cts) {
    assert(port == UART_NUM_1 && uart_open && tx == 39 && rx == 38);
    assert(rts == UART_PIN_NO_CHANGE && cts == UART_PIN_NO_CHANGE);
    return ESP_OK;
}

esp_err_t uart_flush_input(int port) {
    assert(port == UART_NUM_1 && uart_open);
    pending = NULL;
    return ESP_OK;
}

int uart_write_bytes(int port, const void *bytes, unsigned len) {
    assert(port == UART_NUM_1 && uart_open);
    const char *cmd = bytes;
    assert(len == strlen(cmd));
    if (!strcmp(cmd, "AT+MODE=1\r\n") || !strcmp(cmd, "AT+MODE=2\r\n")) {
        ++mode_commands;
        if (mode_errors > 0) {
            --mode_errors;
            pending = "ERROR\r\n";
        } else {
            pending = cmd[8] == '1' ? "SET MODE 1\r\n" : "SET MODE 2\r\n";
        }
    } else if (!strcmp(cmd, "AT+CONNECT=001122AABBCC\r\n")) {
        pending = connect_reply;
    } else if (!strcmp(cmd, "AT+INQUIRING\r\n")) {
        pending = scan_reply;
    } else {
        assert(!strcmp(cmd, "AT+TX=1\r\n") || !strcmp(cmd, "AT+RX=2\r\n"));
    }
    return (int)len;
}

int uart_read_bytes(int port, void *byte, uint32_t len, unsigned timeout) {
    assert(port == UART_NUM_1 && uart_open && len == 1 && timeout > 0);
    if (pending && *pending) {
        *(char *)byte = *pending++;
        return 1;
    }
    now_ms += timeout;
    return 0;
}

esp_err_t uart_driver_delete(int port) {
    assert(port == UART_NUM_1 && uart_open && !channel.allocated);
    uart_open = false;
    pending = NULL;
    return ESP_OK;
}

static void speaker(void) {
    static const int16_t ramp[256] = {0};
    const int16_t maximum_samples[] = {INT16_MAX, INT16_MIN};
    reset();
    assert(audio_output_open(AUDIO_OUTPUT_SPEAKER, NULL, cancelled) == ESP_OK);
    assert(!amp);
    unsigned start = now_ms;
    audio_output_volume(101);
    assert(audio_output_get_volume() == 100);
    assert(audio_output_write_pcm(ramp, 256, cancelled) == ESP_OK);
    assert(now_ms >= start + 20 && amp && writes == 7);
    assert(audio_output_write_pcm(maximum_samples, 2, cancelled) == ESP_OK);
    assert(last_sample == INT32_MIN);
    audio_output_volume(50);
    assert(audio_output_write_pcm(maximum_samples, 2, cancelled) == ESP_OK);
    assert(last_sample == INT32_MIN / 4);
    audio_output_volume(-5);
    assert(audio_output_write_pcm(maximum_samples, 2, cancelled) == ESP_OK && last_sample == 0);
    audio_output_close();
    audio_output_close();
    clean();
}

static void headset(void) {
    static const char address[] = "001122AABBCC";
    const int16_t sample = 1200;
    bt_audio_device_t devices[2];
    size_t count;
    reset();
    assert(audio_output_scan(devices, 2, &count, cancelled) == ESP_OK);
    assert(count == 2 && !strcmp(devices[0].name, "First") && !strcmp(devices[1].name, "Second"));
    clean();
    assert(audio_output_select(address, cancelled) == ESP_OK);
    clean();
    assert(audio_output_open(AUDIO_OUTPUT_HEADSET, address, cancelled) == ESP_OK);
    assert(audio_output_scan(devices, 2, &count, cancelled) == ESP_ERR_INVALID_STATE);
    audio_output_volume(100);
    assert(audio_output_write_pcm(&sample, 1, cancelled) == ESP_OK);
    assert(!amp && writes == 1 && last_sample == sample * 256);
    audio_output_close();
    clean();
    assert(audio_output_select("", cancelled) == ESP_OK);
    clean();
}

static void failures(void) {
    const int16_t sample = 1;
    size_t count;
    bt_audio_device_t device;
    reset();
    mode_errors = 1;
    assert(audio_output_open(AUDIO_OUTPUT_SPEAKER, NULL, cancelled) == ESP_OK);
    assert(mode_commands == 2 && now_ms < 2600);
    audio_output_close();
    clean();
    reset();
    mode_errors = 4;
    assert(audio_output_open(AUDIO_OUTPUT_SPEAKER, NULL, cancelled) == ESP_FAIL && mode_commands == 4);
    clean();
    reset();
    connect_reply = "CONNECTING\r\nCONNECT TIMEOUT\r\n";
    assert(audio_output_open(AUDIO_OUTPUT_HEADSET, "001122AABBCC", cancelled) == ESP_ERR_TIMEOUT);
    assert(now_ms < 1000);
    clean();
    reset();
    scan_reply = "INQUIRING START\r\n";
    cancelled_at = 800;
    assert(audio_output_scan(&device, 1, &count, cancelled) == ESP_ERR_INVALID_STATE && count == 0);
    assert(now_ms < 850);
    clean();
    reset();
    fail_init = 1;
    assert(audio_output_open(AUDIO_OUTPUT_SPEAKER, NULL, cancelled) == ESP_FAIL);
    clean();
    fail_init = 0;
    fail_enable = 1;
    assert(audio_output_open(AUDIO_OUTPUT_SPEAKER, NULL, cancelled) == ESP_FAIL);
    clean();
    fail_enable = 0;
    assert(audio_output_open(AUDIO_OUTPUT_SPEAKER, NULL, cancelled) == ESP_OK);
    short_write = 1;
    assert(audio_output_write_pcm(&sample, 1, cancelled) == ESP_ERR_TIMEOUT && !amp);
    short_write = 0;
    cancelled_at = now_ms + 1;
    assert(audio_output_write_pcm(&sample, 1, cancelled) == ESP_ERR_INVALID_STATE && !amp);
    audio_output_close();
    clean();
}

int main(void) {
    speaker();
    headset();
    failures();
    puts("Audio HAL: 16 kHz slave stereo, speaker timing and gain, headset and scan, cancellation and driver cleanup");
}
