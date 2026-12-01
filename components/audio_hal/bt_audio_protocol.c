/* 中文：串口协议不依赖 ESP-IDF，可在宿主测试分片。/ English: UART protocol parsing is independent of ESP-IDF and can be tested with fragmented input. */
#include "bt_audio_protocol.h"
#include <string.h>

static bool hex(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool bt_audio_address_valid(const char *address) {
    if (!address) return false;
    for (unsigned i = 0; i < 12; ++i) if (!hex((unsigned char)address[i])) return false;
    return address[12] == '\0';
}

bt_audio_event_t bt_audio_feed(bt_audio_lines_t *lines, uint8_t byte, bt_audio_device_t *device) {
    if (byte != '\n' && byte != '\r') {
        if (!byte || lines->used + 1 == sizeof(lines->line)) lines->overflow = true;
        if (!lines->overflow) lines->line[lines->used++] = (char)byte;
        return BT_AUDIO_OTHER;
    }
    size_t length = lines->used;
    bool overflow = lines->overflow;
    lines->used = 0;
    lines->overflow = false;
    if (!length || overflow) return BT_AUDIO_OTHER;
    char *line = lines->line;
    while (length && (line[length - 1] == ' ' || line[length - 1] == '\t')) --length;
    line[length] = 0;
    if (!strcmp(line, "SET MODE 1")) return BT_AUDIO_LOCAL;
    if (!strcmp(line, "SET MODE 2")) return BT_AUDIO_TRANSMIT;
    if (!strcmp(line, "INQ COMPLETE")) return BT_AUDIO_SCAN_DONE;
    if (!strcmp(line, "CONNECT TIMEOUT")) return BT_AUDIO_CONNECT_TIMEOUT;
    if (!strcmp(line, "ERROR") || !strcmp(line, "FAIL") || !strcmp(line, "CONNECT FAIL")) return BT_AUDIO_FAILED;
    if (!strcmp(line, "CONNECT SUCCESS") || !strncmp(line, "CONNECTED DEVICE NAME", 21) || !strncmp(line, "RECONNECT DEVICE NAME", 21)) return BT_AUDIO_CONNECTED;
    if (!device || length < 18 || memcmp(line, "AT+BT:", 6)) return BT_AUDIO_OTHER;
    memcpy(device->address, line + 6, 12);
    device->address[12] = 0;
    if (!bt_audio_address_valid(device->address)) return BT_AUDIO_OTHER;
    size_t name = length - 18;
    if (name >= sizeof(device->name)) name = sizeof(device->name) - 1;
    memcpy(device->name, line + 18, name);
    device->name[name] = 0;
    return BT_AUDIO_DEVICE;
}
