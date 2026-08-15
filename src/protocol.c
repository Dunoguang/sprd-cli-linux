/* protocol.c - 协议处理器（移植自 SprdProtocolHandler.cs）
 * 复刻其 发送/接收/重试/校验和切换/LOG 包跳过 语义 */
#include "sprd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BSL_REP_LOG_CONST 0x0000 /* 响应 type==0 视为 log 包丢弃（原库私有常量） */
#define MAX_READ_LENGTH  0x8000

struct sprd_client {
    sprd_transport_t *transport;
    bool transcode;
    bool use_crc;
    int timeout_ms;
    bool verbose;
    void (*log_cb)(const char *msg, void *ud);
    void *log_ud;

    uint8_t *last_packet;   /* 重试重发用 */
    size_t   last_packet_len;

    uint8_t  rx_buf[SPRD_MAX_PACKET]; /* 残留接收缓冲 */
    size_t   rx_len;   /* 有效字节数 */
    size_t   rx_pos;   /* 消费位置 */
};

const char *sprd_strerror(int err)
{
    switch (err) {
    case SPRD_OK: return "成功";
    case SPRD_ERR_GENERIC: return "一般错误";
    case SPRD_ERR_TIMEOUT: return "响应超时";
    case SPRD_ERR_BAD_PACKET: return "数据包异常";
    case SPRD_ERR_CHECKSUM: return "校验和失败";
    case SPRD_ERR_UNEXPECTED_RESPONSE: return "响应类型异常";
    case SPRD_ERR_NO_DEVICE: return "未找到设备";
    case SPRD_ERR_IO: return "I/O 错误";
    case SPRD_ERR_INVALID_ARG: return "参数错误";
    case SPRD_ERR_NOT_SUPPORTED: return "不支持的操作";
    case SPRD_ERR_PARTITION_NOT_FOUND: return "分区不存在";
    case SPRD_ERR_FILE: return "文件错误";
    case SPRD_ERR_OUT_OF_MEMORY: return "内存不足";
    default: return "未知错误";
    }
}

sprd_client_t *sprd_client_new(sprd_transport_t *t)
{
    sprd_client_t *c = calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->transport = t;
    c->transcode = true;
    c->use_crc = false;
    c->timeout_ms = sprd_transport_get_timeout(t);
    c->verbose = true;
    return c;
}

void sprd_client_free(sprd_client_t *c)
{
    if (!c) return;
    free(c->last_packet);
    free(c);
}

sprd_transport_t *sprd_client_get_transport(sprd_client_t *c) { return c->transport; }
void sprd_client_set_transcode(sprd_client_t *c, bool on) { c->transcode = on; }
void sprd_client_set_use_crc(sprd_client_t *c, bool on)   { c->use_crc = on; }
void sprd_client_set_timeout(sprd_client_t *c, int ms)    { c->timeout_ms = ms; sprd_transport_set_timeout(c->transport, ms); }
int  sprd_client_get_timeout(const sprd_client_t *c)       { return c->timeout_ms; }
void sprd_client_set_verbose(sprd_client_t *c, bool on)   { c->verbose = on; }
void sprd_client_set_log_cb(sprd_client_t *c, void (*cb)(const char *, void *), void *ud)
{ c->log_cb = cb; c->log_ud = ud; }
bool sprd_client_get_transcode(const sprd_client_t *c) { return c->transcode; }
bool sprd_client_get_use_crc(const sprd_client_t *c)   { return c->use_crc; }

void sprd_packet_free(sprd_packet_t *p)
{
    if (!p) return;
    free(p->data);
    p->data = NULL;
    p->len = 0;
    p->type = 0;
}

/* 读 1 字节；rx 缓冲耗尽时 bulk 读补充；超时重发 last_packet（最多 5 次） */
static int client_read_byte(sprd_client_t *c, uint8_t *b, int *retry_count)
{
    while (c->rx_pos >= c->rx_len) {
        c->rx_pos = 0;
        c->rx_len = 0;
        uint8_t chunk[MAX_READ_LENGTH];
        int n = sprd_transport_read(c->transport, chunk, sizeof(chunk));
        if (n < 0)
            return n;
        if (n == 0) {
            if (++(*retry_count) > 5)
                return SPRD_ERR_TIMEOUT;
            if (c->last_packet && c->last_packet_len) {
                int w = sprd_transport_write(c->transport, c->last_packet, c->last_packet_len);
                if (w < 0)
                    return w;
            }
            continue;
        }
        memcpy(c->rx_buf, chunk, (size_t)n);
        c->rx_len = (size_t)n;
    }
    *b = c->rx_buf[c->rx_pos++];
    return SPRD_OK;
}

/* 帧解码状态机（单字节喂入）——独立为全局函数便于单元测试
 * 返回: 1 = 帧完成, 0 = 继续, 负 = 错误 */
int sprd_frame_feed(bool transcode, uint8_t b,
                    uint8_t *frame, int cap,
                    int *wp, int *expected,
                    bool *header_found, bool *in_escaping)
{
    if (transcode) {
        if (*in_escaping) {
            b ^= 0x20;
            *in_escaping = false;
        } else if (b == SPRD_HDLC_ESCAPE) {
            *in_escaping = true;
            return 0;
        }
        if (b == SPRD_HDLC_HEADER) {
            if (!*header_found) {
                *header_found = true;
                return 0;
            }
            return 1;
        }
        if (!*header_found)
            return 0;
    } else {
        if (!*header_found) {
            if (b == SPRD_HDLC_HEADER)
                *header_found = true;
            return 0;
        }
        if (*expected >= 0 && *wp == *expected) {
            if (b != SPRD_HDLC_HEADER)
                return SPRD_ERR_BAD_PACKET;
            return 1;
        }
    }

    if (*wp >= cap)
        return SPRD_ERR_BAD_PACKET;
    frame[(*wp)++] = b;
    if (*wp == 4)
        *expected = (frame[2] << 8 | frame[3]) + 6;
    return 0;
}

/* 接收一帧（含 HDLC 解码），帧内容不含边界 0x7E */
static int client_receive_frame(sprd_client_t *c, uint8_t *frame, int cap, int *frame_len)
{
    bool header_found = false;
    bool in_escaping = false;
    int wp = 0;
    int expected = -1;
    int retries = 0;
    int rc;

    for (;;) {
        uint8_t b;
        rc = client_read_byte(c, &b, &retries);
        if (rc != SPRD_OK)
            return rc;
        rc = sprd_frame_feed(c->transcode, b, frame, cap, &wp, &expected,
                             &header_found, &in_escaping);
        if (rc == 1)
            break;
        if (rc < 0)
            return rc;
    }

    if (wp < 6)
        return SPRD_ERR_BAD_PACKET;
    if (expected >= 0 && wp != expected)
        return SPRD_ERR_BAD_PACKET;
    *frame_len = wp;
    return SPRD_OK;
}

/* 校验和验证：先按当前策略，失败试另一种并切换 */
static int client_validate_checksum(sprd_client_t *c, const uint8_t *frame, int len)
{
    uint16_t received = (uint16_t)((frame[len - 2] << 8) | frame[len - 1]);
    const uint8_t *parts[1] = { frame };
    size_t lens[1] = { (size_t)(len - 2) };

    uint16_t first = c->use_crc ? sprd_crc16(parts, lens, 1)
                                : sprd_checksum(parts, lens, 1);
    if (first == received)
        return SPRD_OK;
    uint16_t second = !c->use_crc ? sprd_crc16(parts, lens, 1)
                                  : sprd_checksum(parts, lens, 1);
    if (second == received) {
        c->use_crc = !c->use_crc;
        return SPRD_OK;
    }
    return SPRD_ERR_CHECKSUM;
}

static int client_build_packet(sprd_client_t *c, const uint8_t *frame, int len,
                               sprd_packet_t *out)
{
    uint16_t type = (uint16_t)((frame[0] << 8) | frame[1]);
    uint16_t dlen = (uint16_t)((frame[2] << 8) | frame[3]);
    if (len != dlen + 6)
        return SPRD_ERR_BAD_PACKET;

    out->type = type;
    out->len = dlen;
    out->data = malloc(dlen ? dlen : 1);
    if (!out->data)
        return SPRD_ERR_OUT_OF_MEMORY;
    memcpy(out->data, frame + 4, dlen);

    if (c->verbose && c->log_cb) {
        char msg[64];
        snprintf(msg, sizeof(msg), "接收: 0x%04X", type);
        c->log_cb(msg, c->log_ud);
    }
    return SPRD_OK;
}

/* 对应 ReceivePacketInternal */
static int client_receive_packet_internal(sprd_client_t *c, sprd_packet_t *out)
{
    uint8_t frame[SPRD_MAX_PACKET];
    int flen;
    int rc = client_receive_frame(c, frame, sizeof(frame), &flen);
    if (rc != SPRD_OK)
        return rc;
    rc = client_validate_checksum(c, frame, flen);
    if (rc != SPRD_OK)
        return rc;
    return client_build_packet(c, frame, flen, out);
}

/* 对应 SendRetryRequest */
static int client_send_retry(sprd_client_t *c, sprd_packet_t *out)
{
    if (c->last_packet && c->last_packet_len) {
        int w = sprd_transport_write(c->transport, c->last_packet, c->last_packet_len);
        if (w < 0)
            return w;
    }
    return client_receive_packet_internal(c, out);
}

/* 对应 ReceivePacket：循环处理校验失败/坏包/LOG 包 */
static int client_receive_packet(sprd_client_t *c, sprd_packet_t *out)
{
    for (;;) {
        int rc = client_receive_packet_internal(c, out);
        if (rc == SPRD_ERR_CHECKSUM) {
            rc = client_send_retry(c, out);
            if (rc == SPRD_ERR_CHECKSUM) {
                c->use_crc = !c->use_crc;
                rc = client_send_retry(c, out);
            }
        } else if (rc == SPRD_ERR_BAD_PACKET) {
            rc = client_send_retry(c, out);
        }
        if (rc != SPRD_OK)
            return rc;
        if (out->type == BSL_REP_LOG_CONST) {
            sprd_packet_free(out);
            continue;
        }
        return SPRD_OK;
    }
}

/* 只发送（不等待响应）——流水线预发用 */
int sprd_client_send_packet_only(sprd_client_t *c, uint16_t type,
                                 const uint8_t *data, size_t len)
{
    if (!c)
        return SPRD_ERR_INVALID_ARG;
    if (len > SPRD_MAX_PACKET)
        return SPRD_ERR_INVALID_ARG;
    uint8_t encoded[SPRD_MAX_PACKET];
    size_t elen;
    int rc = sprd_hdlc_encode(type, data, len, c->transcode, c->use_crc,
                              encoded, sizeof(encoded), &elen);
    if (rc != SPRD_OK)
        return rc;
    free(c->last_packet);
    c->last_packet = malloc(elen ? elen : 1);
    if (!c->last_packet)
        return SPRD_ERR_OUT_OF_MEMORY;
    memcpy(c->last_packet, encoded, elen);
    c->last_packet_len = elen;
    int w = sprd_transport_write(c->transport, encoded, elen);
    if (w < 0)
        return w;
    if (c->verbose && c->log_cb) {
        char msg[64];
        snprintf(msg, sizeof(msg), "发送: 0x%04X", type);
        c->log_cb(msg, c->log_ud);
    }
    return SPRD_OK;
}

/* 只接收一包（带重试/校验切换/LOG 跳过）——流水线收响应用 */
int sprd_client_receive_packet_only(sprd_client_t *c, sprd_packet_t *out)
{
    if (!c || !out)
        return SPRD_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    return client_receive_packet(c, out);
}

int sprd_client_send_and_receive(sprd_client_t *c, uint16_t type,
                                 const uint8_t *data, size_t len,
                                 sprd_packet_t *out)
{
    if (!c || !out)
        return SPRD_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (len > SPRD_MAX_PACKET)
        return SPRD_ERR_INVALID_ARG;

    uint8_t encoded[SPRD_MAX_PACKET];
    size_t elen;
    int rc = sprd_hdlc_encode(type, data, len, c->transcode, c->use_crc,
                              encoded, sizeof(encoded), &elen);
    if (rc != SPRD_OK)
        return rc;

    free(c->last_packet);
    c->last_packet = malloc(elen ? elen : 1);
    if (!c->last_packet)
        return SPRD_ERR_OUT_OF_MEMORY;
    memcpy(c->last_packet, encoded, elen);
    c->last_packet_len = elen;

    int w = sprd_transport_write(c->transport, encoded, elen);
    if (w < 0)
        return w;
    if (c->verbose && c->log_cb) {
        char msg[64];
        snprintf(msg, sizeof(msg), "发送: 0x%04X", type);
        c->log_cb(msg, c->log_ud);
    }
    return client_receive_packet(c, out);
}

int sprd_client_send_bytes_and_receive_packet(sprd_client_t *c,
                                               const uint8_t *data, size_t len,
                                               sprd_packet_t *out)
{
    if (!c || !out)
        return SPRD_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (len > SPRD_MAX_PACKET)
        return SPRD_ERR_INVALID_ARG;
    free(c->last_packet);
    c->last_packet = malloc(len ? len : 1);
    if (!c->last_packet)
        return SPRD_ERR_OUT_OF_MEMORY;
    memcpy(c->last_packet, data, len);
    c->last_packet_len = len;
    int w = sprd_transport_write(c->transport, data, len);
    if (w < 0)
        return w;
    return client_receive_packet(c, out);
}

int sprd_client_send_bytes_and_receive_bytes(sprd_client_t *c,
                                             const uint8_t *data, size_t len,
                                             uint8_t **out, size_t *out_len)
{
    if (!c || !out || !out_len)
        return SPRD_ERR_INVALID_ARG;
    int w = sprd_transport_write(c->transport, data, len);
    if (w < 0)
        return w;
    uint8_t *buf = malloc(SPRD_MAX_PACKET);
    if (!buf)
        return SPRD_ERR_OUT_OF_MEMORY;
    int n = sprd_transport_read(c->transport, buf, SPRD_MAX_PACKET);
    if (n < 0) {
        free(buf);
        return n;
    }
    *out = buf;
    *out_len = (size_t)n;
    return SPRD_OK;
}
