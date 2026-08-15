/* hdlc.c - HDLC 帧编码（移植自 HdlcEncoder.cs） */
#include "sprd.h"
#include <string.h>

int sprd_hdlc_encode(uint16_t type, const uint8_t *data, size_t len,
                     bool transcode, bool use_crc,
                     uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!out || !out_len)
        return SPRD_ERR_INVALID_ARG;

    if (type == SPRD_HDLC_HEADER) {
        if (out_cap < 1)
            return SPRD_ERR_INVALID_ARG;
        out[0] = SPRD_HDLC_HEADER;
        *out_len = 1;
        return SPRD_OK;
    }

    uint8_t header[4];
    uint8_t footer[2];
    header[0] = (uint8_t)(type >> 8);
    header[1] = (uint8_t)(type & 0xFF);
    header[2] = (uint8_t)(len >> 8);
    header[3] = (uint8_t)(len & 0xFF);

    const uint8_t *parts[2] = { header, data };
    size_t lens[2] = { 4, len };
    uint16_t sum = use_crc ? sprd_crc16(parts, lens, 2)
                           : sprd_checksum(parts, lens, 2);
    footer[0] = (uint8_t)(sum >> 8);
    footer[1] = (uint8_t)(sum & 0xFF);

    size_t pos = 0;
    if (pos >= out_cap) return SPRD_ERR_INVALID_ARG;
    out[pos++] = SPRD_HDLC_HEADER;

    if (transcode) {
        const uint8_t *bufs[3] = { header, data, footer };
        size_t blens[3] = { 4, len, 2 };
        for (int b = 0; b < 3; b++) {
            for (size_t i = 0; i < blens[b]; i++) {
                uint8_t c = bufs[b][i];
                if (c == SPRD_HDLC_ESCAPE || c == SPRD_HDLC_HEADER) {
                    if (pos + 2 > out_cap) return SPRD_ERR_INVALID_ARG;
                    out[pos++] = SPRD_HDLC_ESCAPE;
                    out[pos++] = (uint8_t)(c ^ 0x20);
                } else {
                    if (pos + 1 > out_cap) return SPRD_ERR_INVALID_ARG;
                    out[pos++] = c;
                }
            }
        }
    } else {
        /* 不转义：header + data + footer */
        if (pos + 4 + len + 2 > out_cap)
            return SPRD_ERR_INVALID_ARG;
        memcpy(out + pos, header, 4);
        pos += 4;
        if (len) {
            memcpy(out + pos, data, len);
            pos += len;
        }
        memcpy(out + pos, footer, 2);
        pos += 2;
    }

    if (pos >= out_cap) return SPRD_ERR_INVALID_ARG;
    out[pos++] = SPRD_HDLC_HEADER;
    *out_len = pos;
    return SPRD_OK;
}
