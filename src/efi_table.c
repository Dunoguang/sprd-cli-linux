/* efi_table.c - GPT 分区表解析（移植自 EfiTableUtils.cs，MemoryStream 版语义） */
#include "sprd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EFI_SECTOR_SIZE 512
#define EFI_SIGNATURE   "EFI PART"

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)(p[0] | p[1] << 8 | p[2] << 16 | p[3] << 24); }
static uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32;
}

int sprd_efi_get_partitions(const uint8_t *data, size_t len,
                            sprd_partition_t **parts_out, int *count_out)
{
    if (!data || !parts_out || !count_out)
        return SPRD_ERR_INVALID_ARG;
    *parts_out = NULL;
    *count_out = 0;

    /* 在 32 个扇区内搜索 "EFI PART" */
    int sector_index = -1;
    for (int i = 0; i < 32; i++) {
        size_t off = (size_t)i * EFI_SECTOR_SIZE;
        if (off + 8 > len)
            break;
        if (memcmp(data + off, EFI_SIGNATURE, 8) == 0) {
            sector_index = i;
            break;
        }
    }
    if (sector_index < 0)
        return SPRD_ERR_GENERIC; /* 未找到 GPT */

    size_t hdr_off = (size_t)sector_index * EFI_SECTOR_SIZE;
    if (hdr_off + 92 > len)
        return SPRD_ERR_GENERIC;
    const uint8_t *hdr = data + hdr_off;
    /* hdr: sig(8) rev(4) hdr_size(4) crc(4) rsvd(4) cur_lba(8) backup(8)
     *      first_usable(8) last_usable(8) guid(16) entry_lba(8)
     *      num_entries(4) entry_size(4) array_crc(4) */
    uint64_t entry_lba = rd64(hdr + 72);
    uint32_t num_entries = rd32(hdr + 80);
    uint32_t entry_size = rd32(hdr + 84);
    if (entry_size < 128)
        entry_size = 128;

    size_t entries_off = (size_t)entry_lba * EFI_SECTOR_SIZE;
    if (entries_off + (size_t)num_entries * entry_size > len)
        return SPRD_ERR_GENERIC;

    sprd_partition_t *parts = malloc(sizeof(sprd_partition_t) * (num_entries ? num_entries : 1));
    if (!parts)
        return SPRD_ERR_OUT_OF_MEMORY;
    int count = 0;

    for (uint32_t i = 0; i < num_entries; i++) {
        const uint8_t *e = data + entries_off + (size_t)i * entry_size;
        uint64_t first_lba = rd64(e + 32);
        uint64_t last_lba = rd64(e + 40);
        if (first_lba == 0 && last_lba == 0)
            continue;
        /* 分区名: 72 字节 UTF-16LE */
        char name[SPRD_PART_NAME_MAX + 1];
        size_t n = 0;
        for (int j = 0; j < 36; j++) {
            uint16_t ch = rd16(e + 56 + j * 2);
            if (ch == 0)
                break;
            if (ch < 0x80 && n < SPRD_PART_NAME_MAX)
                name[n++] = (char)ch;
        }
        name[n] = 0;
        uint64_t size_bytes = (last_lba - first_lba + 1) * EFI_SECTOR_SIZE;
        snprintf(parts[count].name, sizeof(parts[count].name), "%s", name);
        parts[count].size = size_bytes;
        parts[count].indices_to_mb = 20;
        count++;
    }

    *parts_out = parts;
    *count_out = count;
    return SPRD_OK;
}

int sprd_efi_get_partitions_from_file(const char *path,
                                      sprd_partition_t **parts_out, int *count_out,
                                      bool *is_emmc_out)
{
    if (!path || !parts_out || !count_out)
        return SPRD_ERR_INVALID_ARG;
    *parts_out = NULL;
    *count_out = 0;
    if (is_emmc_out)
        *is_emmc_out = false;

    FILE *fp = fopen(path, "rb");
    if (!fp)
        return SPRD_ERR_FILE;
    fseek(fp, 0, SEEK_END);
    long flen = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)flen);
    if (!buf) {
        fclose(fp);
        return SPRD_ERR_OUT_OF_MEMORY;
    }
    size_t rd = fread(buf, 1, (size_t)flen, fp);
    fclose(fp);
    if (rd != (size_t)flen) {
        free(buf);
        return SPRD_ERR_FILE;
    }
    if (is_emmc_out) {
        /* 原库: sectorIndex == 1 表示 eMMC 布局 */
        *is_emmc_out = false;
        for (int i = 0; i < 32; i++) {
            size_t off = (size_t)i * 512;
            if (off + 8 > rd)
                break;
            if (memcmp(buf + off, "EFI PART", 8) == 0) {
                *is_emmc_out = (i == 1);
                break;
            }
        }
    }
    int rc = sprd_efi_get_partitions(buf, rd, parts_out, count_out);
    free(buf);
    return rc;
}
