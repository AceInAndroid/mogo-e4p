/* 中文：BH1098G UART 行解析和配对命令。/ English: BH1098G UART line parsing and pairing commands. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    BT_AUDIO_OTHER, BT_AUDIO_LOCAL, BT_AUDIO_TRANSMIT, BT_AUDIO_DEVICE, BT_AUDIO_SCAN_DONE, BT_AUDIO_CONNECTED,
    BT_AUDIO_FAILED, BT_AUDIO_CONNECT_TIMEOUT,
} bt_audio_event_t;

typedef struct { char line[96]; size_t used; bool overflow; } bt_audio_lines_t;
typedef struct { char address[13], name[64]; } bt_audio_device_t;
/// 完整行才产生事件，长行丢弃到分隔符。/ Emit only complete lines and discard an overlong line up to its delimiter.
bt_audio_event_t bt_audio_feed(bt_audio_lines_t *lines, uint8_t byte, bt_audio_device_t *device);
bool bt_audio_address_valid(const char *address);
