/* 协议层单元测试：与 Python 独立实现交叉验证
 * 用法:
 *   test_protocol checksum <hex1> [hex2 ...]   # SprdChecksum 多段
 *   test_protocol crc16   <hex1> [hex2 ...]    # CRC16 0x1021 多段
 *   test_protocol crc16nv <hex>                 # CRC16NV 查表
 *   test_protocol hdlc <type> <transcode> <usecrc> <hex>
 */
#include "sprd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int hex2bin(const char *hex, uint8_t *out, size_t cap)
{
    size_t n = strlen(hex);
    if (n % 2) return -1;
    if (n / 2 > cap) return -1;
    for (size_t i = 0; i < n; i += 2) {
        unsigned v;
        if (sscanf(hex + i, "%2x", &v) != 1) return -1;
        out[i / 2] = (uint8_t)v;
    }
    return (int)(n / 2);
}

int main(int argc, char **argv)
{
    if (argc < 2) return 1;
    const char *mode = argv[1];

    if (strcmp(mode, "checksum") == 0 || strcmp(mode, "crc16") == 0) {
        int n = argc - 2;
        const uint8_t **parts = calloc((size_t)n, sizeof(uint8_t *));
        size_t *lens = calloc((size_t)n, sizeof(size_t));
        uint8_t **bufs = calloc((size_t)n, sizeof(uint8_t *));
        for (int i = 0; i < n; i++) {
            bufs[i] = malloc(65536);
            int l = hex2bin(argv[i + 2], bufs[i], 65536);
            if (l < 0) return 2;
            parts[i] = bufs[i];
            lens[i] = (size_t)l;
        }
        uint16_t r = (strcmp(mode, "crc16") == 0)
                         ? sprd_crc16(parts, lens, n)
                         : sprd_checksum(parts, lens, n);
        printf("0x%04X\n", r);
        for (int i = 0; i < n; i++) free(bufs[i]);
        free(parts); free(lens); free(bufs);
        return 0;
    }

    if (strcmp(mode, "crc16nv") == 0) {
        uint8_t buf[65536];
        int l = hex2bin(argv[2], buf, sizeof(buf));
        if (l < 0) return 2;
        printf("0x%04X\n", sprd_crc16nv(buf, (size_t)l));
        return 0;
    }

    if (strcmp(mode, "decode") == 0) {
        /* argv[2]=transcode argv[3]=encoded hex -> 输出帧内容 hex */
        extern int sprd_frame_feed(bool, uint8_t, uint8_t *, int, int *, int *, bool *, bool *);
        bool transcode = atoi(argv[2]) != 0;
        uint8_t buf[131072];
        int l = hex2bin(argv[3], buf, sizeof(buf));
        if (l < 0) return 2;
        uint8_t frame[65536];
        int wp = 0, expected = -1;
        bool hf = false, ie = false;
        int done = 0;
        for (int i = 0; i < l; i++) {
            int rc = sprd_frame_feed(transcode, buf[i], frame, sizeof(frame),
                                     &wp, &expected, &hf, &ie);
            if (rc == 1) { done = 1; break; }
            if (rc < 0) { break; }
        }
        if (!done) { printf("INCOMPLETE\n"); return 0; }
        for (int i = 0; i < wp; i++)
            printf("%02X", frame[i]);
        printf("\n");
        return 0;
    }

    if (strcmp(mode, "hdlc") == 0) {
        uint16_t type = (uint16_t)strtoul(argv[2], NULL, 0);
        bool transcode = atoi(argv[3]) != 0;
        bool usecrc = atoi(argv[4]) != 0;
        uint8_t buf[65536];
        int l = hex2bin(argv[5], buf, sizeof(buf));
        if (l < 0) return 2;
        uint8_t out[131072];
        size_t out_len = 0;
        int rc = sprd_hdlc_encode(type, buf, (size_t)l, transcode, usecrc,
                                  out, sizeof(out), &out_len);
        if (rc != SPRD_OK) {
            printf("ERR\n");
            return 0;
        }
        for (size_t i = 0; i < out_len; i++)
            printf("%02X", out[i]);
        printf("\n");
        return 0;
    }

    return 1;
}
