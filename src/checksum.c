/* checksum.c - 三种校验和实现（移植自 SPRDClientCore C# 版） */
#include "sprd.h"
#include <string.h>

#include "crc16nv_table.inc"

/* ---------------- SprdChecksum ---------------- */
/*
 * 原算法（C#）：
 *   uint sum = 0; int i = 0;
 *   对每段 data: i = i%2==0 ? 0 : 1;  // 跨段保持 16-bit 对齐
 *     while (i+1 < len) { sum += data[i] | data[i+1]<<8; i += 2; }
 *   若最后 i < len（末段剩 1 字节）: sum += 最后一段[i];
 *   sum = (sum>>16) + (sum&0xFFFF); sum += sum>>16;
 *   result = ~sum; 若 notExchange 直接返回，否则交换高低字节。
 */
uint16_t sprd_checksum_ex(bool not_exchange_odd,
                          const uint8_t *const *parts, const size_t *lens, int nparts)
{
    uint32_t sum = 0;
    int i = 0;
    size_t length = 0;
    const uint8_t *last = NULL;

    for (int p = 0; p < nparts; p++) {
        const uint8_t *data = parts[p];
        last = data;
        length = lens[p];
        i = (i % 2 == 0) ? 0 : 1;
        while ((size_t)(i + 1) < length) {
            sum += (uint32_t)(data[i] | (data[i + 1] << 8));
            i += 2;
        }
    }
    if (nparts > 0 && (size_t)i < length)
        sum += last[i];

    sum = (sum >> 16) + (sum & 0xFFFF);
    sum += sum >> 16;
    uint16_t result = (uint16_t)~sum;
    if (not_exchange_odd)
        return result;
    return (uint16_t)((result << 8) | (result >> 8));
}

uint16_t sprd_checksum(const uint8_t *const *parts, const size_t *lens, int nparts)
{
    return sprd_checksum_ex(false, parts, lens, nparts);
}

/* ---------------- CRC16 (poly 0x1021) ---------------- */
uint16_t sprd_crc16(const uint8_t *const *parts, const size_t *lens, int nparts)
{
    uint16_t crc = 0;
    for (int p = 0; p < nparts; p++) {
        for (size_t j = 0; j < lens[p]; j++) {
            crc ^= (uint16_t)(parts[p][j] << 8);
            for (int k = 0; k < 8; k++) {
                bool msb = (crc & 0x8000) != 0;
                crc <<= 1;
                if (msb)
                    crc ^= 0x1021;
            }
        }
    }
    return crc;
}

/* ---------------- CRC16 NV (查表) ---------------- */
uint16_t sprd_crc16nv(const uint8_t *data, size_t len)
{
    uint16_t crc = 0;
    for (size_t i = 0; i < len; i++)
        crc = (uint16_t)((crc >> 8) ^ crc16nv_table[(crc ^ data[i]) & 0xFF]);
    return crc;
}
