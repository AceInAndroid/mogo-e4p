/* 中文：E-INK4 Plus 原厂 BH1098G 串口控制，停播仅释放 UART。/ English: Vendor-defined BH1098G control for E-INK4 Plus, releasing UART on stop. */
#include "bt_audio_bh1098.h"
#include "board_hardware.h"
#include "driver/uart.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define AUDIO_UART UART_NUM_1
static bool s_open;
static bt_audio_lines_t s_lines;

static esp_err_t send(const char *command) {
    int size = strlen(command);
    return uart_write_bytes(AUDIO_UART, command, size) == size ? ESP_OK : ESP_FAIL;
}

static bool wait_ms(unsigned milliseconds, audio_output_cancel_fn cancel) {
    int64_t deadline = esp_timer_get_time() + (int64_t)milliseconds * 1000;
    while (esp_timer_get_time() < deadline) {
        if (cancel && cancel()) return false;
        vTaskDelay(pdMS_TO_TICKS(20) + 1);
    }
    return !cancel || !cancel();
}

static bt_audio_event_t receive(bt_audio_device_t *device) {
    uint8_t byte;
    if (uart_read_bytes(AUDIO_UART, &byte, 1, pdMS_TO_TICKS(20) + 1) == 1)
        return bt_audio_feed(&s_lines, byte, device);
    return BT_AUDIO_OTHER;
}

static esp_err_t await(bt_audio_event_t expected, unsigned ms, audio_output_cancel_fn cancel) {
    int64_t deadline = esp_timer_get_time() + (int64_t)ms * 1000;
    while (esp_timer_get_time() < deadline) {
        if (cancel && cancel()) return ESP_ERR_INVALID_STATE;
        bt_audio_event_t event = receive(NULL);
        if (event == expected) return ESP_OK;
        if (event == BT_AUDIO_FAILED) return ESP_FAIL;
        if (expected == BT_AUDIO_CONNECTED && event == BT_AUDIO_CONNECT_TIMEOUT) return ESP_ERR_TIMEOUT;
    }
    return ESP_ERR_TIMEOUT;
}

esp_err_t bt_audio_open(audio_output_route_t route, const char *address, audio_output_cancel_fn cancel) {
    if (s_open) return ESP_ERR_INVALID_STATE;
    if (address && *address && !bt_audio_address_valid(address)) return ESP_ERR_INVALID_ARG;
    board_audio_pins_t pins;
    if (!board_audio_pins(&pins)) return ESP_ERR_NOT_SUPPORTED;
    uart_config_t uart = {.baud_rate = 115200, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT};
    esp_err_t err = uart_driver_install(AUDIO_UART, 512, 0, 0, NULL, 0);
    if (err != ESP_OK) return err;
    s_open = true;
    if ((err = uart_param_config(AUDIO_UART, &uart)) != ESP_OK ||
        (err = uart_set_pin(AUDIO_UART, pins.uart_tx, pins.uart_rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE)) != ESP_OK)
        goto fail;
    bool headset = route == AUDIO_OUTPUT_HEADSET;
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        if (cancel && cancel()) { err = ESP_ERR_INVALID_STATE; goto fail; }
        uart_flush_input(AUDIO_UART);
        s_lines = (bt_audio_lines_t){0};
        err = send(headset ? "AT+TX=1\r\n" : "AT+RX=2\r\n");
        if (err == ESP_OK && !wait_ms(700, cancel)) err = ESP_ERR_INVALID_STATE;
        if (err == ESP_OK) err = send(headset ? "AT+MODE=2\r\n" : "AT+MODE=1\r\n");
        if (err == ESP_OK) err = await(headset ? BT_AUDIO_TRANSMIT : BT_AUDIO_LOCAL, 1000, cancel);
        if (err == ESP_OK) break;
        if (err == ESP_ERR_INVALID_STATE) goto fail;
        if (attempt < 3 && !wait_ms(1000, cancel)) {
            err = ESP_ERR_INVALID_STATE;
            goto fail;
        }
    }
    if (err != ESP_OK) goto fail;
    if (headset && address && *address) {
        char command[28];
        snprintf(command, sizeof(command), "AT+CONNECT=%s\r\n", address);
        err = send(command);
        if (err == ESP_OK) err = await(BT_AUDIO_CONNECTED, 6000, cancel);
        if (err != ESP_OK) goto fail;
    }
    return ESP_OK;
fail:
    bt_audio_close();
    return err;
}

esp_err_t bt_audio_scan(bt_audio_device_t *devices, size_t capacity, size_t *count, audio_output_cancel_fn cancel) {
    if (!s_open || !devices || !count) return ESP_ERR_INVALID_ARG;
    *count = 0;
    esp_err_t err = send("AT+INQUIRING\r\n");
    if (err != ESP_OK) return err;
    int64_t deadline = esp_timer_get_time() + 12000000;
    while (esp_timer_get_time() < deadline) {
        if (cancel && cancel()) return ESP_ERR_INVALID_STATE;
        bt_audio_device_t item = {0};
        bt_audio_event_t event = receive(&item);
        if (event == BT_AUDIO_SCAN_DONE) return ESP_OK;
        if (event == BT_AUDIO_FAILED) return ESP_FAIL;
        if (event != BT_AUDIO_DEVICE || *count >= capacity) continue;
        bool duplicate = false;
        for (size_t i = 0; i < *count; ++i) duplicate |= !strcasecmp(devices[i].address, item.address);
        if (!duplicate) devices[(*count)++] = item;
    }
    return ESP_ERR_TIMEOUT;
}

void bt_audio_close(void) {
    if (s_open) uart_driver_delete(AUDIO_UART);
    s_open = false;
    s_lines = (bt_audio_lines_t){0};
}
