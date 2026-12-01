/*
 * SPDX-FileCopyrightText: 2026 mogo-e4p contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：轻量 RFC 6762 mDNS 报文构造（_mogo-sync._tcp.local）与 lwIP UDP 组播发送。
 * English: Lightweight RFC 6762 mDNS packet builder (_mogo-sync._tcp.local) and lwIP UDP multicast sender.
 */
#include "wifi_transfer_mdns.h"

#include <stdio.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "lwip/inet.h"
#include "lwip/sockets.h"
#endif

static bool put_u16(uint8_t *buf, size_t cap, size_t *pos, uint16_t v) {
    if (*pos + 2u > cap) return false;
    buf[(*pos)++] = (uint8_t)(v >> 8);
    buf[(*pos)++] = (uint8_t)(v & 0xFFu);
    return true;
}

static bool put_u32(uint8_t *buf, size_t cap, size_t *pos, uint32_t v) {
    if (*pos + 4u > cap) return false;
    buf[(*pos)++] = (uint8_t)((v >> 24) & 0xFFu);
    buf[(*pos)++] = (uint8_t)((v >> 16) & 0xFFu);
    buf[(*pos)++] = (uint8_t)((v >> 8) & 0xFFu);
    buf[(*pos)++] = (uint8_t)(v & 0xFFu);
    return true;
}

static bool put_label(uint8_t *buf, size_t cap, size_t *pos, const char *label) {
    size_t len = strlen(label);
    if (!len || len > 63u || *pos + 1u + len > cap) return false;
    buf[(*pos)++] = (uint8_t)len;
    memcpy(buf + *pos, label, len);
    *pos += len;
    return true;
}

static bool put_service_name(uint8_t *buf, size_t cap, size_t *pos) {
    return put_label(buf, cap, pos, "_mogo-sync") &&
           put_label(buf, cap, pos, "_tcp") &&
           put_label(buf, cap, pos, "local") &&
           (*pos < cap && ((buf[(*pos)++] = 0), true));
}

static bool put_instance_name(uint8_t *buf, size_t cap, size_t *pos, const char *instance) {
    return put_label(buf, cap, pos, instance) && put_service_name(buf, cap, pos);
}

static bool put_host_name(uint8_t *buf, size_t cap, size_t *pos, const char *host) {
    return put_label(buf, cap, pos, host) &&
           put_label(buf, cap, pos, "local") &&
           (*pos < cap && ((buf[(*pos)++] = 0), true));
}

static bool put_txt_kv(uint8_t *buf, size_t cap, size_t *pos, const char *kv) {
    size_t len = strlen(kv);
    if (!len || len > 255u || *pos + 1u + len > cap) return false;
    buf[(*pos)++] = (uint8_t)len;
    memcpy(buf + *pos, kv, len);
    *pos += len;
    return true;
}

size_t wifi_mdns_build_announce(const wifi_mdns_service_t *svc, uint8_t *out, size_t cap) {
    if (!svc || !out || cap < 64u || !svc->instance[0] || !svc->host[0] || !svc->port) return 0;
    size_t pos = 0;

    // DNS Header: ID=0, Flags=0x8400 (Response + Authoritative), QD=0, AN=4, NS=0, AR=0
    if (!put_u16(out, cap, &pos, 0x0000u) ||
        !put_u16(out, cap, &pos, 0x8400u) ||
        !put_u16(out, cap, &pos, 0x0000u) ||
        !put_u16(out, cap, &pos, 0x0004u) ||
        !put_u16(out, cap, &pos, 0x0000u) ||
        !put_u16(out, cap, &pos, 0x0000u)) {
        return 0;
    }

    // 1. PTR: _mogo-sync._tcp.local -> <instance>._mogo-sync._tcp.local
    if (!put_service_name(out, cap, &pos) ||
        !put_u16(out, cap, &pos, 12u) ||     // TYPE PTR
        !put_u16(out, cap, &pos, 0x0001u) || // CLASS IN
        !put_u32(out, cap, &pos, svc->ttl)) {
        return 0;
    }
    size_t rdlen_pos = pos;
    if (!put_u16(out, cap, &pos, 0u)) return 0;
    size_t rdata_start = pos;
    if (!put_instance_name(out, cap, &pos, svc->instance)) return 0;
    uint16_t rdlen = (uint16_t)(pos - rdata_start);
    out[rdlen_pos] = (uint8_t)(rdlen >> 8);
    out[rdlen_pos + 1u] = (uint8_t)(rdlen & 0xFFu);

    // 2. SRV: <instance>._mogo-sync._tcp.local -> <host>.local:<port>
    if (!put_instance_name(out, cap, &pos, svc->instance) ||
        !put_u16(out, cap, &pos, 33u) ||     // TYPE SRV
        !put_u16(out, cap, &pos, 0x8001u) || // CLASS IN + cache-flush
        !put_u32(out, cap, &pos, svc->ttl)) {
        return 0;
    }
    rdlen_pos = pos;
    if (!put_u16(out, cap, &pos, 0u)) return 0;
    rdata_start = pos;
    if (!put_u16(out, cap, &pos, 0u) || // priority
        !put_u16(out, cap, &pos, 0u) || // weight
        !put_u16(out, cap, &pos, svc->port) ||
        !put_host_name(out, cap, &pos, svc->host)) {
        return 0;
    }
    rdlen = (uint16_t)(pos - rdata_start);
    out[rdlen_pos] = (uint8_t)(rdlen >> 8);
    out[rdlen_pos + 1u] = (uint8_t)(rdlen & 0xFFu);

    // 3. TXT: <instance>._mogo-sync._tcp.local
    if (!put_instance_name(out, cap, &pos, svc->instance) ||
        !put_u16(out, cap, &pos, 16u) ||     // TYPE TXT
        !put_u16(out, cap, &pos, 0x8001u) || // CLASS IN + cache-flush
        !put_u32(out, cap, &pos, svc->ttl)) {
        return 0;
    }
    rdlen_pos = pos;
    if (!put_u16(out, cap, &pos, 0u)) return 0;
    rdata_start = pos;
    char kv[64];
    snprintf(kv, sizeof(kv), "id=%s", svc->instance);
    if (!put_txt_kv(out, cap, &pos, kv)) return 0;
    snprintf(kv, sizeof(kv), "ver=%s", svc->fw_version[0] ? svc->fw_version : "unknown");
    if (!put_txt_kv(out, cap, &pos, kv)) return 0;
    if (!put_txt_kv(out, cap, &pos, "screen=684x1216") ||
        !put_txt_kv(out, cap, &pos, "proto=1")) {
        return 0;
    }
    rdlen = (uint16_t)(pos - rdata_start);
    out[rdlen_pos] = (uint8_t)(rdlen >> 8);
    out[rdlen_pos + 1u] = (uint8_t)(rdlen & 0xFFu);

    // 4. A: <host>.local -> IPv4
    if (!put_host_name(out, cap, &pos, svc->host) ||
        !put_u16(out, cap, &pos, 1u) ||      // TYPE A
        !put_u16(out, cap, &pos, 0x8001u) || // CLASS IN + cache-flush
        !put_u32(out, cap, &pos, svc->ttl) ||
        !put_u16(out, cap, &pos, 4u)) {
        return 0;
    }
    if (pos + 4u > cap) return 0;
    memcpy(out + pos, svc->ipv4, 4u);
    pos += 4u;
    return pos;
}

bool wifi_mdns_send_announce(const wifi_mdns_service_t *svc) {
    uint8_t packet[WIFI_MDNS_PACKET_MAX];
    size_t len = wifi_mdns_build_announce(svc, packet, sizeof(packet));
    if (!len) return false;
#ifdef ESP_PLATFORM
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) return false;
    uint8_t ttl = 255u;
    (void)setsockopt(sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
    struct sockaddr_in dst = {0};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(WIFI_MDNS_PORT);
    dst.sin_addr.s_addr = inet_addr("224.0.0.251");
    ssize_t sent = sendto(sock, packet, len, 0, (const struct sockaddr *)&dst, sizeof(dst));
    close(sock);
    return sent == (ssize_t)len;
#else
    (void)packet;
    return true;
#endif
}
