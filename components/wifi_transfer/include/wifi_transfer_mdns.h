/*
 * SPDX-FileCopyrightText: 2026 mogo-e4p contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：面向局域网自动发现的零堆分配 RFC 6762 mDNS 广播包构造与 UDP 组播发送。
 * English: Zero-allocation RFC 6762 mDNS announcement builder and UDP multicast sender for LAN auto-discovery.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WIFI_MDNS_PACKET_MAX 512u
#define WIFI_MDNS_PORT       5353u

typedef struct {
    char instance[32];    ///< 服务实例名（如 mogo-A1B2） / Service instance name (e.g. mogo-A1B2)
    char host[32];        ///< 主机名不含 .local（如 mogo-a1b2） / Hostname without .local
    char fw_version[32];  ///< 固件版本（如 1.2.4） / Firmware version string
    uint8_t ipv4[4];      ///< 设备 IPv4 地址 / Device IPv4 address bytes
    uint16_t port;        ///< HTTP 服务端口（默认 80） / HTTP service port (default 80)
    uint32_t ttl;         ///< TTL 秒数（0 表示下线 Goodbye） / Record TTL in seconds (0 = goodbye)
} wifi_mdns_service_t;

/// 构造包含 PTR/SRV/TXT/A 四条记录的 RFC 6762 mDNS 广播报文；失败返回 0。
/// Build an RFC 6762 mDNS announcement packet with PTR, SRV, TXT and A records; returns 0 on error.
size_t wifi_mdns_build_announce(const wifi_mdns_service_t *svc, uint8_t *out, size_t cap);

/// 通过 UDP 组播 224.0.0.251:5353 发送一次 mDNS 广播（宿主构建为空操作）。
/// Send one mDNS announcement packet to 224.0.0.251:5353 (no-op on host builds).
bool wifi_mdns_send_announce(const wifi_mdns_service_t *svc);

#ifdef __cplusplus
}
#endif
