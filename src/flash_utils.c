/* flash_utils.c - 高层 Flash 操作（移植自 SprdFlashUtils.cs） */
#include "sprd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>

/* ---------- 常见分区名（NULL 结尾） ---------- */
const char *const sprd_common_partitions[] = {
    "splloader","prodnv", "miscdata", "recovery", "misc", "trustos", "trustos_bak",
    "sml", "sml_bak", "uboot", "uboot_bak", "logo","logo_1","logo_2","logo_3","logo_4",
    "logo_5","logo_6","fbootlogo",
    "l_fixnv1", "l_fixnv2", "l_runtimenv1", "l_runtimenv2",
    "gpsgl", "gpsbd", "wcnmodem", "persist", "l_modem",
    "l_deltanv", "l_gdsp", "l_ldsp", "pm_sys", "boot",
    "system", "cache","vendor", "uboot_log", "userdata","dtb","socko","vbmeta",
    "vbmeta_bak","vbmeta_system",
    "trustos_a", "trustos_b", "sml_a", "sml_b", "teecfg","teecfg_a", "teecfg_b",
    "uboot_a", "uboot_b", "gnssmodem_a", "gnssmodem_b", "wcnmodem_a",
    "wcnmodem_b", "l_modem_a", "l_modem_b", "l_deltanv_a", "l_deltanv_b",
    "l_gdsp_a", "l_gdsp_b", "l_ldsp_a", "l_ldsp_b", "l_agdsp_a", "l_agdsp_b",
    "l_cdsp_a", "l_cdsp_b", "pm_sys_a", "pm_sys_b", "boot_a", "boot_b",
    "vendor_boot_a", "vendor_boot_b", "dtb_a", "dtb_b", "dtbo_a", "dtbo_b",
    "super", "socko_a", "socko_b", "odmko_a", "odmko_b", "vbmeta_a", "vbmeta_b",
    "metadata", "sysdumpdb", "vbmeta_system_a", "vbmeta_system_b",
    "vbmeta_vendor_a", "vbmeta_vendor_b", "vbmeta_system_ext_a",
    "vbmeta_system_ext_b", "vbmeta_product_a","nr_fixnv1","nr_fixnv2",
    "nr_runtimenv1","nr_runtimenv2",
    "nr_pmsys","nr_agdsp","nr_modem","nr_v3phy","nr_nrphy","nr_nrdsp1","nr_nrdsp2",
    "nr_deltanv","m_raw","m_data","m_webui","ubipac", "vbmeta_product_b",
    "user_partition",
    NULL
};

/* ---------- 内部结构 ---------- */
struct sprd_flash {
    sprd_client_t *client;
    uint64_t now_bytes;
    uint16_t per_block_size;
    double percentage;
    bool is_sprd4_after_diag;
    void (*log_cb)(const char *msg, void *ud);
    void (*progress_cb)(int percent, void *ud);
    void (*status_cb)(const char *status, void *ud);
    void *ud;
    volatile int cancel;
};

sprd_flash_t *sprd_flash_new(sprd_client_t *client)
{
    sprd_flash_t *f = calloc(1, sizeof(*f));
    if (!f) return NULL;
    f->client = client;
    f->per_block_size = 0xFE00;
    f->percentage = 100.0;
    return f;
}

void sprd_flash_free(sprd_flash_t *f)
{
    free(f);
}

sprd_client_t *sprd_flash_get_client(sprd_flash_t *f) { return f->client; }

void sprd_flash_set_log_cb(sprd_flash_t *f, void (*cb)(const char *, void *), void *ud)
{ f->log_cb = cb; f->ud = ud; }
void sprd_flash_set_progress_cb(sprd_flash_t *f, void (*cb)(int, void *), void *ud)
{ f->progress_cb = cb; f->ud = ud; }
void sprd_flash_set_status_cb(sprd_flash_t *f, void (*cb)(const char *, void *), void *ud)
{ f->status_cb = cb; f->ud = ud; }
void sprd_flash_set_per_block_size(sprd_flash_t *f, uint16_t size) { f->per_block_size = size; }
uint16_t sprd_flash_get_per_block_size(const sprd_flash_t *f) { return f->per_block_size; }
void sprd_flash_set_percentage(sprd_flash_t *f, double pct) { f->percentage = pct; }
uint64_t sprd_flash_get_now_bytes(const sprd_flash_t *f) { return f->now_bytes; }

static void flash_log(sprd_flash_t *f, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
static void flash_log(sprd_flash_t *f, const char *fmt, ...)
{
    if (!f->log_cb) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    f->log_cb(buf, f->ud);
}

/* ---------- 辅助 ---------- */
static void utf16le_from_ascii(const char *s, uint8_t *out, size_t max_bytes)
{
    size_t i = 0;
    while (s[i] && (i + 1) * 2 <= max_bytes) {
        out[i * 2] = (uint8_t)s[i];
        out[i * 2 + 1] = 0;
        i++;
    }
    for (size_t j = i * 2; j < max_bytes; j++)
        out[j] = 0;
}

/* 选择分区请求: 76B(32位) / 80B(64位): 72B UTF-16LE 名称 + size LE */
static void make_select_partition_request(const char *part_name, uint64_t size,
                                          uint8_t *buf, size_t *buf_len)
{
    bool use64 = (size >> 32) != 0;
    size_t len = use64 ? 80 : 76;
    memset(buf, 0, len);
    utf16le_from_ascii(part_name, buf, 72);
    buf[72] = (uint8_t)(size & 0xFF);
    buf[73] = (uint8_t)((size >> 8) & 0xFF);
    buf[74] = (uint8_t)((size >> 16) & 0xFF);
    buf[75] = (uint8_t)((size >> 24) & 0xFF);
    if (use64) {
        buf[76] = (uint8_t)((size >> 32) & 0xFF);
        buf[77] = (uint8_t)((size >> 40) & 0xFF);
        buf[78] = (uint8_t)((size >> 48) & 0xFF);
        buf[79] = (uint8_t)((size >> 56) & 0xFF);
    }
    *buf_len = len;
}

/* 读分区请求: 8B(32位) / 12B(64位): size LE + offset lo LE [+ offset hi LE] */
static void make_read_partition_request(uint32_t now_read_size, uint64_t now_read_offset,
                                        bool use64, uint8_t *buf, size_t *buf_len)
{
    size_t len = use64 ? 12 : 8;
    memset(buf, 0, len);
    buf[0] = (uint8_t)(now_read_size & 0xFF);
    buf[1] = (uint8_t)((now_read_size >> 8) & 0xFF);
    buf[2] = (uint8_t)((now_read_size >> 16) & 0xFF);
    buf[3] = (uint8_t)((now_read_size >> 24) & 0xFF);
    buf[4] = (uint8_t)(now_read_offset & 0xFF);
    buf[5] = (uint8_t)((now_read_offset >> 8) & 0xFF);
    buf[6] = (uint8_t)((now_read_offset >> 16) & 0xFF);
    buf[7] = (uint8_t)((now_read_offset >> 24) & 0xFF);
    if (use64) {
        buf[8]  = (uint8_t)((now_read_offset >> 32) & 0xFF);
        buf[9]  = (uint8_t)((now_read_offset >> 40) & 0xFF);
        buf[10] = (uint8_t)((now_read_offset >> 48) & 0xFF);
        buf[11] = (uint8_t)((now_read_offset >> 56) & 0xFF);
    }
    *buf_len = len;
}

bool sprd_flash_send_and_check(sprd_flash_t *f, uint16_t send_type, uint16_t expected_type)
{
    sprd_packet_t res = {0};
    int rc = sprd_client_send_and_receive(f->client, send_type, NULL, 0, &res);
    if (rc != SPRD_OK) {
        flash_log(f, "发送 0x%04X 失败: %s", send_type, sprd_strerror(rc));
        return false;
    }
    if (res.type == SPRD_REP_VERIFY_ERROR) {
        sprd_client_set_use_crc(f->client, !sprd_client_get_use_crc(f->client));
        sprd_packet_free(&res);
        rc = sprd_client_send_and_receive(f->client, send_type, NULL, 0, &res);
        if (rc != SPRD_OK) {
            flash_log(f, "重发 0x%04X 失败: %s", send_type, sprd_strerror(rc));
            sprd_packet_free(&res);
            return false;
        }
    }
    bool ok = (res.type == expected_type);
    if (!ok)
        flash_log(f, "0x%04X 响应类型异常: 0x%04X (期望 0x%04X)",
                  send_type, res.type, expected_type);
    sprd_packet_free(&res);
    return ok;
}

int sprd_flash_power_on(sprd_flash_t *f)
{
    sprd_packet_t p = {0};
    int rc = sprd_client_send_and_receive(f->client, SPRD_CMD_NORMAL_RESET, NULL, 0, &p);
    sprd_packet_free(&p);
    return rc;
}

int sprd_flash_shutdown(sprd_flash_t *f)
{
    sprd_packet_t p = {0};
    int rc = sprd_client_send_and_receive(f->client, SPRD_CMD_POWER_OFF, NULL, 0, &p);
    sprd_packet_free(&p);
    return rc;
}

int sprd_flash_set_bootloader_lock(sprd_flash_t *f, bool lock)
{
    sprd_packet_t p = {0};
    int rc = sprd_client_send_and_receive(f->client,
                lock ? SPRD_CMD_LOCK_BOOTLOADER : SPRD_CMD_UNLOCK_BOOTLOADER, NULL, 0, &p);
    if (rc != SPRD_OK) {
        sprd_packet_free(&p);
        return rc;
    }
    bool ok = (p.type == SPRD_REP_SET_BOOTLOADER_SUCCESS);
    sprd_packet_free(&p);
    return ok ? SPRD_OK : SPRD_ERR_NOT_SUPPORTED;
}

/* misc 分区 0x40 处写命令（boot-recovery 魔数在 0x0） */
static void make_misc_reset_data(uint8_t *data, size_t len, sprd_reset_mode_t mode)
{
    memset(data, 0, len);
    const char *magic = "boot-recovery";
    memcpy(data, magic, strlen(magic));
    const char *cmd = NULL;
    switch (mode) {
    case SPRD_RESET_FACTORY: cmd = "recovery\n--wipe_data\n"; break;
    case SPRD_RESET_FASTBOOT: cmd = "recovery\n--fastboot\n"; break;
    default: return;
    }
    memcpy(data + 0x40, cmd, strlen(cmd));
}

int sprd_flash_reset_to_custom_mode(sprd_flash_t *f, sprd_reset_mode_t mode)
{
    if (!sprd_flash_check_partition_exist(f, "misc"))
        return SPRD_ERR_PARTITION_NOT_FOUND;
    uint8_t data[0x800];
    make_misc_reset_data(data, sizeof(data), mode);
    return sprd_flash_write_partition_patch(f, "misc", data, sizeof(data), 0);
}

int sprd_flash_set_active_slot(sprd_flash_t *f, sprd_slot_t slot)
{
    if (!sprd_flash_check_partition_exist(f, "misc"))
        return SPRD_ERR_PARTITION_NOT_FOUND;
    static const uint8_t payload_a[32] = {
        0x5F, 0x61, 0x00, 0x00, 0x42, 0x43, 0x41, 0x42,
        0x01, 0x02, 0x00, 0x00, 0x6F, 0x00, 0x1E, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0xE6, 0xBF, 0xEA, 0xC5
    };
    static const uint8_t payload_b[32] = {
        0x5F, 0x62, 0x00, 0x00, 0x42, 0x43, 0x41, 0x42,
        0x01, 0x02, 0x00, 0x00, 0x1E, 0x00, 0x6F, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x9E, 0xE2, 0x10, 0x70
    };
    const uint8_t *payload = (slot == SPRD_SLOT_A) ? payload_a : payload_b;
    return sprd_flash_write_partition_patch(f, "misc", payload, 32, 0x800);
}

int sprd_flash_set_dm_verity(sprd_flash_t *f, bool enable, sprd_partition_t *parts, int count)
{
    if (!sprd_flash_check_partition_exist(f, "vbmeta"))
        return SPRD_ERR_PARTITION_NOT_FOUND;
    uint8_t byte = enable ? 0 : 1; /* 禁用=1, 启用=0（原库语义） */
    int rc = sprd_flash_write_partition_without_verify(f, "vbmeta", parts, count,
                                                       &byte, 1, 0x7B);
    if (rc == SPRD_OK)
        flash_log(f, "%sDM-verity", enable ? "已启用" : "已禁用");
    return rc;
}

/* ================= ConnectToDevice ================= */
int sprd_flash_connect(sprd_flash_t *f, bool is_reconnected,
                       sprd_stage_t *sprd_mode_out, sprd_stage_t *stage_out)
{
    int orig_timeout = sprd_client_get_timeout(f->client);
    if (!is_reconnected)
        sprd_client_set_timeout(f->client, 500);

    sprd_packet_t packet = {0};
    int rc = sprd_client_send_and_receive(f->client,
                is_reconnected ? SPRD_CMD_CONNECT : SPRD_CMD_CHECK_BAUD, NULL, 0, &packet);
    if (rc == SPRD_ERR_TIMEOUT) {
        if (!is_reconnected) {
            flash_log(f, "尝试重新连接设备");
            sprd_packet_free(&packet);
            rc = sprd_client_send_and_receive(f->client, SPRD_CMD_CONNECT, NULL, 0, &packet);
        } else {
            sprd_packet_free(&packet);
            sprd_client_set_timeout(f->client, orig_timeout);
            return rc;
        }
    }
    sprd_client_set_timeout(f->client, orig_timeout);
    if (rc != SPRD_OK) {
        sprd_packet_free(&packet);
        return rc;
    }

    flash_log(f, "尝试发送握手包");
    int ret = SPRD_OK;
    switch (packet.type) {
    default:
        ret = SPRD_ERR_UNEXPECTED_RESPONSE;
        break;
    case SPRD_REP_UNSUPPORTED_COMMAND:
        flash_log(f, "已与fdl2握手");
        sprd_client_set_transcode(f->client, false);
        {
            sprd_packet_t p2 = {0};
            int r2 = sprd_client_send_and_receive(f->client, SPRD_CMD_DISABLE_TRANSCODE, NULL, 0, &p2);
            sprd_packet_free(&p2);
            if (r2 != SPRD_OK) { ret = r2; break; }
        }
        flash_log(f, "已尝试取消0x7d转码");
        *sprd_mode_out = SPRD_STAGE_SPRD3;
        *stage_out = SPRD_STAGE_FDL2;
        break;
    case SPRD_REP_VERIFY_ERROR:
        flash_log(f, "验证失败");
        sprd_packet_free(&packet);
        rc = sprd_client_send_and_receive(f->client, SPRD_CMD_CONNECT, NULL, 0, &packet);
        if (rc != SPRD_OK) { ret = rc; break; }
        {
            bool crc_now = sprd_client_get_use_crc(f->client);
            flash_log(f, "已尝试重新与%s握手", crc_now ? "BROM" : "FDL1");
            *sprd_mode_out = SPRD_STAGE_SPRD3;
            *stage_out = crc_now ? SPRD_STAGE_BROM : SPRD_STAGE_FDL1;
        }
        break;
    case SPRD_REP_VER: {
        if (!is_reconnected) {
            sprd_packet_t p2 = {0};
            int r2 = sprd_client_send_and_receive(f->client, SPRD_CMD_CONNECT, NULL, 0, &p2);
            sprd_packet_free(&p2);
            if (r2 != SPRD_OK) { ret = r2; break; }
        }
        {
            bool crc_now = sprd_client_get_use_crc(f->client);
            bool is_autod = false;
            for (size_t i = 0; i + 4 < packet.len; i++) {
                if (tolower(packet.data[i]) == 'a' &&
                    strncasecmp((char *)packet.data + i, "autod", 5) == 0) {
                    is_autod = true;
                    break;
                }
            }
            flash_log(f, "已尝试与%s握手", crc_now ? "BROM" : "FDL1");
            *sprd_mode_out = is_autod ? SPRD_STAGE_SPRD4 : SPRD_STAGE_SPRD3;
            *stage_out = crc_now ? SPRD_STAGE_BROM : SPRD_STAGE_FDL1;
        }
        break;
    }
    case SPRD_REP_ACK: {
        bool crc_now = sprd_client_get_use_crc(f->client);
        flash_log(f, "已尝试与%s握手", crc_now ? "BROM" : "FDL1");
        *sprd_mode_out = f->is_sprd4_after_diag ? SPRD_STAGE_SPRD4 : SPRD_STAGE_SPRD3;
        *stage_out = crc_now ? SPRD_STAGE_BROM : SPRD_STAGE_FDL1;
        f->is_sprd4_after_diag = false;
        break;
    }
    }
    sprd_packet_free(&packet);
    if (ret != SPRD_OK)
        return ret;
    return SPRD_OK;
}

/* ================= SendFile ================= */
int sprd_flash_send_file(sprd_flash_t *f, const char *path, uint32_t start_addr,
                         uint16_t per_block_size, bool send_end_data)
{
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return SPRD_ERR_FILE;
    fseek(fp, 0, SEEK_END);
    long total_size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (total_size <= 0) {
        fclose(fp);
        return SPRD_ERR_FILE;
    }

    uint8_t header[8];
    header[0] = (uint8_t)(start_addr >> 24);
    header[1] = (uint8_t)((start_addr >> 16) & 0xFF);
    header[2] = (uint8_t)((start_addr >> 8) & 0xFF);
    header[3] = (uint8_t)(start_addr & 0xFF);
    uint32_t tsize = (uint32_t)total_size;
    header[4] = (uint8_t)(tsize >> 24);
    header[5] = (uint8_t)((tsize >> 16) & 0xFF);
    header[6] = (uint8_t)((tsize >> 8) & 0xFF);
    header[7] = (uint8_t)(tsize & 0xFF);

    sprd_packet_t resp = {0};
    int rc = sprd_client_send_and_receive(f->client, SPRD_CMD_START_DATA, header, 8, &resp);
    if (rc != SPRD_OK) { fclose(fp); return rc; }
    if (resp.type != SPRD_REP_ACK) {
        sprd_packet_free(&resp);
        fclose(fp);
        return SPRD_ERR_UNEXPECTED_RESPONSE;
    }
    sprd_packet_free(&resp);

    uint16_t pbs = per_block_size ? per_block_size : 528;
    uint8_t *block = malloc(pbs);
    if (!block) { fclose(fp); return SPRD_ERR_OUT_OF_MEMORY; }

    long offset = 0;
    while (offset < total_size) {
        size_t n = (size_t)(total_size - offset);
        if (n > pbs)
            n = pbs;
        if (fread(block, 1, n, fp) != n) {
            free(block);
            fclose(fp);
            return SPRD_ERR_FILE;
        }
        rc = sprd_client_send_and_receive(f->client, SPRD_CMD_MIDST_DATA, block, n, &resp);
        if (rc != SPRD_OK) {
            free(block);
            fclose(fp);
            return rc;
        }
        if (resp.type != SPRD_REP_ACK) {
            sprd_packet_free(&resp);
            free(block);
            fclose(fp);
            return SPRD_ERR_UNEXPECTED_RESPONSE;
        }
        sprd_packet_free(&resp);
        offset += (long)n;
        f->now_bytes += n;
        if (f->progress_cb)
            f->progress_cb((int)((double)offset / total_size * f->percentage), f->ud);
    }
    free(block);

    if (send_end_data) {
        rc = sprd_client_send_and_receive(f->client, SPRD_CMD_END_DATA, NULL, 0, &resp);
        if (rc != SPRD_OK) { fclose(fp); return rc; }
        if (resp.type != SPRD_REP_ACK) {
            sprd_packet_free(&resp);
            fclose(fp);
            return SPRD_ERR_UNEXPECTED_RESPONSE;
        }
        sprd_packet_free(&resp);
    }
    fclose(fp);
    flash_log(f, "成功发送文件至 0x%08X", start_addr);
    return SPRD_OK;
}

/* ================= ExecuteDataAndConnect / GetDaInfo ================= */
/* EXEC_DATA 执行后设备重启 USB（BROM→FDL1→FDL2 切换），旧句柄失效。
 * 等待设备消失并重新打开；即使错过消失窗口，reopen 也会重新枚举新设备。 */
static int flash_reconnect(sprd_flash_t *f, int gone_timeout_ms, int open_timeout_ms)
{
    sprd_transport_t *t = sprd_client_get_transport(f->client);
    sprd_transport_wait_gone(t, gone_timeout_ms); /* 忽略：设备可能已消失/错过 */
    return sprd_transport_reopen(t, open_timeout_ms);
}
int sprd_flash_get_da_info(const uint8_t *data, size_t len, sprd_da_info_t *out)
{
    if (!out)
        return SPRD_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (len <= 6)
        return SPRD_OK;

    if (len >= 4 && (uint32_t)(data[0] | data[1] << 8 | data[2] << 16 | data[3] << 24) == 0x7477656E) {
        /* "newen" TLV 格式 */
        size_t pos = 4;
        while (pos + 4 <= len) {
            uint16_t type = (uint16_t)(data[pos] | data[pos + 1] << 8);
            uint16_t length = (uint16_t)(data[pos + 2] | data[pos + 3] << 8);
            pos += 4;
            switch (type) {
            case 0: /* bDisableHDLC */
                if (pos + 4 <= len)
                    out->b_disable_hdlc = (uint32_t)(data[pos] | data[pos + 1] << 8 |
                                                     data[pos + 2] << 16 | data[pos + 3] << 24);
                break;
            case 2: /* bSupportRawData */
                if (pos < len)
                    out->b_support_raw_data = data[pos];
                break;
            case 3: /* dwFlushSize */
                if (pos + 4 <= len)
                    out->dw_flush_size = (uint32_t)(data[pos] | data[pos + 1] << 8 |
                                                    data[pos + 2] << 16 | data[pos + 3] << 24);
                break;
            case 6: /* dwStorageType */
                if (pos + 4 <= len)
                    out->dw_storage_type = (uint32_t)(data[pos] | data[pos + 1] << 8 |
                                                      data[pos + 2] << 16 | data[pos + 3] << 24);
                break;
            default:
                break;
            }
            pos += length;
        }
        return SPRD_OK;
    }

    /* 固定布局 */
    size_t off = 0;
    if (off + 4 <= len) {
        out->dw_version = (uint32_t)(data[off] | data[off + 1] << 8 | data[off + 2] << 16 | data[off + 3] << 24);
        off += 4;
    }
    if (off + 4 <= len) {
        out->b_disable_hdlc = (uint32_t)(data[off] | data[off + 1] << 8 | data[off + 2] << 16 | data[off + 3] << 24);
        off += 4;
    }
    if (off < len)
        out->b_is_old_memory = data[off++];
    if (off < len)
        out->b_support_raw_data = data[off++];
    if (off + 2 <= len) {
        out->b_reserve[0] = data[off];
        out->b_reserve[1] = data[off + 1];
        off += 2;
    }
    if (off + 4 <= len) {
        out->dw_flush_size = (uint32_t)(data[off] | data[off + 1] << 8 | data[off + 2] << 16 | data[off + 3] << 24);
        off += 4;
    }
    if (off + 4 <= len) {
        out->dw_storage_type = (uint32_t)(data[off] | data[off + 1] << 8 | data[off + 2] << 16 | data[off + 3] << 24);
        off += 4;
    }
    for (int i = 0; i < 59 && off + 4 <= len; i++, off += 4)
        out->dw_reserve[i] = (uint32_t)(data[off] | data[off + 1] << 8 | data[off + 2] << 16 | data[off + 3] << 24);
    return SPRD_OK;
}

int sprd_flash_execute_and_connect(sprd_flash_t *f, sprd_stage_t stage,
                                   bool is_after_exec_addr, sprd_da_info_t *da_out)
{
    switch (stage) {
    case SPRD_STAGE_BROM:
        if (!is_after_exec_addr) {
            if (!sprd_flash_send_and_check(f, SPRD_CMD_EXEC_DATA, SPRD_REP_ACK))
                return SPRD_ERR_UNEXPECTED_RESPONSE;
        }
        flash_log(f, "已执行fdl1");
        /* 设备重启进入 FDL1（USB 重枚举），等待并重开 */
        flash_log(f, "等待设备重新连接");
        {
            int r = flash_reconnect(f, 5000, 15000);
            if (r != SPRD_OK)
                return r;
        }
        sprd_client_set_use_crc(f->client, false);
        flash_log(f, "FDL1 CHECK_BAUD...");
        if (!sprd_flash_send_and_check(f, SPRD_CMD_CHECK_BAUD, SPRD_REP_ACK))
            return SPRD_ERR_UNEXPECTED_RESPONSE;
        flash_log(f, "FDL1 CONNECT...");
        if (!sprd_flash_send_and_check(f, SPRD_CMD_CONNECT, SPRD_REP_ACK))
            return SPRD_ERR_UNEXPECTED_RESPONSE;
        flash_log(f, "已与fdl1握手");
        if (!sprd_flash_send_and_check(f, SPRD_CMD_KEEP_CHARGE, SPRD_REP_ACK))
            return SPRD_ERR_UNEXPECTED_RESPONSE;
        flash_log(f, "已尝试保持充电状态");
        return SPRD_OK;
    case SPRD_STAGE_FDL1: {
        sprd_packet_t p = {0};
        int rc = sprd_client_send_and_receive(f->client, SPRD_CMD_EXEC_DATA, NULL, 0, &p);
        if (rc != SPRD_OK)
            return rc;
        if (da_out)
            sprd_flash_get_da_info(p.data, p.len, da_out);
        sprd_packet_free(&p);
        flash_log(f, "已执行fdl2");
        /* 设备重启进入 FDL2（USB 重枚举），等待并重开 */
        flash_log(f, "等待设备重新连接");
        rc = flash_reconnect(f, 5000, 15000);
        if (rc != SPRD_OK)
            return rc;
        flash_log(f, "FDL2 DISABLE_TRANSCODE...");
        if (!sprd_flash_send_and_check(f, SPRD_CMD_DISABLE_TRANSCODE, SPRD_REP_ACK))
            return SPRD_ERR_UNEXPECTED_RESPONSE;
        flash_log(f, "已尝试取消0x7d转码");
        sprd_client_set_transcode(f->client, false);
        return SPRD_OK;
    }
    default:
        return SPRD_ERR_INVALID_ARG;
    }
}

/* ================= CheckPartitionExist ================= */
bool sprd_flash_check_partition_exist(sprd_flash_t *f, const char *part_name)
{
    if (!part_name || !part_name[0])
        return false;
    uint8_t req[80];
    size_t req_len;
    make_select_partition_request(part_name, 0x8, req, &req_len);

    sprd_packet_t p = {0};
    int rc = sprd_client_send_and_receive(f->client, SPRD_CMD_READ_START, req, req_len, &p);
    if (rc != SPRD_OK)
        return false;
    if (p.type == SPRD_REP_ACK) {
        sprd_packet_free(&p);
        uint8_t temp[8] = { 8, 0, 0, 0, 0, 0, 0, 0 };
        rc = sprd_client_send_and_receive(f->client, SPRD_CMD_READ_MIDST, temp, 8, &p);
        if (rc != SPRD_OK)
            return false;
        uint16_t mid_type = p.type;
        sprd_packet_free(&p);
        sprd_client_send_and_receive(f->client, SPRD_CMD_READ_END, NULL, 0, &p);
        sprd_packet_free(&p);
        return mid_type == SPRD_REP_READ_FLASH;
    }
    sprd_packet_free(&p);
    sprd_client_send_and_receive(f->client, SPRD_CMD_READ_END, NULL, 0, &p);
    sprd_packet_free(&p);
    return false;
}

/* ================= GetPartitionSize ================= */
uint64_t sprd_flash_get_partition_size(sprd_flash_t *f, const char *part_name)
{
    char name[SPRD_PART_NAME_MAX + 1];
    snprintf(name, sizeof(name), "%s", part_name);

    if (strstr(name, "nv1") || strstr(name, "nv2")) {
        /* 1 → 2 替换（全部） */
        for (char *c = name; *c; c++)
            if (*c == '1') *c = '2';
        uint8_t req[80];
        size_t req_len;
        make_select_partition_request(name, 8, req, &req_len);
        sprd_packet_t p = {0};
        int rc = sprd_client_send_and_receive(f->client, SPRD_CMD_READ_START, req, req_len, &p);
        if (rc != SPRD_OK)
            return 0;
        if (p.type != SPRD_REP_ACK) {
            sprd_packet_free(&p);
            return 0;
        }
        sprd_packet_free(&p);
        uint8_t temp[8] = { 8, 0, 0, 0, 0, 0, 0, 0 };
        rc = sprd_client_send_and_receive(f->client, SPRD_CMD_READ_MIDST, temp, 8, &p);
        if (rc != SPRD_OK)
            return 0;
        if (p.type != SPRD_REP_READ_FLASH) {
            sprd_packet_free(&p);
            return 0;
        }
        uint32_t magic = 0, sz = 0;
        if (p.len >= 8) {
            magic = (uint32_t)(p.data[0] | p.data[1] << 8 | p.data[2] << 16 | p.data[3] << 24);
            sz = (uint32_t)(p.data[4] | p.data[5] << 8 | p.data[6] << 16 | p.data[7] << 24);
        }
        sprd_packet_free(&p);
        sprd_client_send_and_receive(f->client, SPRD_CMD_READ_END, NULL, 0, &p);
        sprd_packet_free(&p);
        if (magic != 0x00004E56)
            return 0;
        return sz;
    }

    int end = 20;
    uint64_t offset = 0;
    bool incrementing = true;
    uint8_t req[80];
    size_t req_len;
    make_select_partition_request(name, 0xFFFFFFFFULL, req, &req_len);
    sprd_packet_t p = {0};
    int rc = sprd_client_send_and_receive(f->client, SPRD_CMD_READ_START, req, req_len, &p);
    if (rc != SPRD_OK)
        return 0;
    uint16_t temp_type = p.type;
    sprd_packet_free(&p);
    bool nand_mode = (temp_type != SPRD_REP_ACK);

    if (nand_mode) {
        sprd_client_send_and_receive(f->client, SPRD_CMD_READ_END, NULL, 0, &p);
        sprd_packet_free(&p);
        int low = 1, high = 1;
        int valid = 0;
        while (1) {
            uint8_t r2[80];
            size_t r2_len;
            make_select_partition_request(name, (uint64_t)high * 128ULL * 1024ULL, r2, &r2_len);
            rc = sprd_client_send_and_receive(f->client, SPRD_CMD_READ_START, r2, r2_len, &p);
            if (rc != SPRD_OK)
                return 0;
            valid = (p.type == SPRD_REP_ACK);
            sprd_packet_free(&p);
            sprd_client_send_and_receive(f->client, SPRD_CMD_READ_END, NULL, 0, &p);
            sprd_packet_free(&p);
            if (!valid)
                break;
            low = high;
            high *= 2;
        }
        int i_min = high;
        while (low <= high) {
            int mid = low + (high - low) / 2;
            uint8_t r2[80];
            size_t r2_len;
            make_select_partition_request(name, (uint64_t)mid * 128ULL * 1024ULL, r2, &r2_len);
            rc = sprd_client_send_and_receive(f->client, SPRD_CMD_READ_START, r2, r2_len, &p);
            if (rc != SPRD_OK)
                return 0;
            valid = (p.type == SPRD_REP_ACK);
            sprd_packet_free(&p);
            sprd_client_send_and_receive(f->client, SPRD_CMD_READ_END, NULL, 0, &p);
            sprd_packet_free(&p);
            if (valid)
                low = mid + 1;
            else {
                i_min = mid;
                high = mid - 1;
            }
        }
        offset = (uint64_t)(i_min - 1) * 128 * 1024;
    } else {
        uint8_t data[12];
        for (int i = end; i >= end;) {
            uint64_t trial = offset + (1ULL << i) - (1ULL << end);
            uint32_t low32 = (uint32_t)trial;
            uint32_t high32 = (uint32_t)(trial >> 32);
            data[0] = 4; data[1] = 0; data[2] = 0; data[3] = 0;
            data[4] = (uint8_t)(low32 & 0xFF); data[5] = (uint8_t)((low32 >> 8) & 0xFF);
            data[6] = (uint8_t)((low32 >> 16) & 0xFF); data[7] = (uint8_t)((low32 >> 24) & 0xFF);
            data[8] = (uint8_t)(high32 & 0xFF); data[9] = (uint8_t)((high32 >> 8) & 0xFF);
            data[10] = (uint8_t)((high32 >> 16) & 0xFF); data[11] = (uint8_t)((high32 >> 24) & 0xFF);
            rc = sprd_client_send_and_receive(f->client, SPRD_CMD_READ_MIDST, data, 12, &p);
            if (rc != SPRD_OK)
                return 0;
            uint16_t resp = p.type;
            sprd_packet_free(&p);
            if (incrementing) {
                if (resp != SPRD_REP_READ_FLASH) {
                    if (trial == 0) break;
                    offset += 1ULL << (i - 1);
                    i -= 2;
                    incrementing = false;
                } else {
                    i = (i == 10) ? i + 11 : i + 1;
                }
            } else {
                if (resp == SPRD_REP_READ_FLASH)
                    offset += 1ULL << i;
                i--;
            }
        }
        sprd_client_send_and_receive(f->client, SPRD_CMD_READ_END, NULL, 0, &p);
        sprd_packet_free(&p);
    }
    flash_log(f, "%s分区大小：%lluMB", part_name, (unsigned long long)(offset >> 20));
    return offset;
}

/* ================= ErasePartition ================= */
int sprd_flash_erase_partition(sprd_flash_t *f, const char *part_name, int timeout_ms)
{
    int orig_timeout = sprd_client_get_timeout(f->client);
    sprd_client_set_timeout(f->client, timeout_ms > 0 ? timeout_ms : 40000);
    uint8_t req[80];
    size_t req_len;
    make_select_partition_request(part_name, 0, req, &req_len);
    sprd_packet_t p = {0};
    int rc = sprd_client_send_and_receive(f->client, SPRD_CMD_ERASE_FLASH, req, req_len, &p);
    if (rc == SPRD_OK && p.type == SPRD_REP_ACK)
        flash_log(f, "已擦除%s分区", part_name);
    else if (rc == SPRD_OK)
        flash_log(f, "擦除%s分区失败", part_name);
    sprd_packet_free(&p);
    sprd_client_set_timeout(f->client, orig_timeout);
    return rc;
}

/* ================= WritePartition（直接写） ================= */
static int write_partition_nv(sprd_flash_t *f, const char *part_name,
                              const uint8_t *data, size_t len)
{
    /* fixnv1 NV 文件特殊处理 */
    uint32_t offset = 0;
    uint32_t length = 4;
    uint8_t *data_bytes = malloc(len ? len : 1);
    if (!data_bytes)
        return SPRD_ERR_OUT_OF_MEMORY;
    memcpy(data_bytes, data, len);

    if (len >= 4 && (uint32_t)(data_bytes[0] | data_bytes[1] << 8 |
                               data_bytes[2] << 16 | data_bytes[3] << 24) == 0x4E56)
        offset += 0x200;

    while (1) {
        if (offset + length + 4 > len) { free(data_bytes); return SPRD_ERR_GENERIC; }
        uint16_t t0 = (uint16_t)(data_bytes[offset + length] | data_bytes[offset + length + 1] << 8);
        uint16_t t1 = (uint16_t)(data_bytes[offset + length + 2] | data_bytes[offset + length + 3] << 8);
        if (t1 == 0) { free(data_bytes); return SPRD_ERR_GENERIC; } /* 损坏的NV文件 */
        length += t1 + 4;
        uint32_t aligned = (length + 3) & 0xFFFFFFFC;
        length += aligned - length;
        if (offset + length + 2 > len) { free(data_bytes); return SPRD_ERR_GENERIC; }
        t0 = (uint16_t)(data_bytes[offset + length] | data_bytes[offset + length + 1] << 8);
        if (t0 == 0xFFFF) {
            length += 8;
            break;
        }
    }
    if (offset + length > len) { free(data_bytes); return SPRD_ERR_GENERIC; }

    /* CRC16NV 计算 tempBytes = data[offset+2 .. offset+length] */
    uint16_t crc = sprd_crc16nv(data_bytes + offset + 2, length - 2);
    data_bytes[offset] = (uint8_t)(crc >> 8);     /* 大端写回（原库 Reverse 后写入） */
    data_bytes[offset + 1] = (uint8_t)(crc & 0xFF);

    /* startData: 72B UTF-16LE 名 + length LE + checksum LE */
    uint8_t start_data[80];
    memset(start_data, 0, sizeof(start_data));
    utf16le_from_ascii(part_name, start_data, 72);
    start_data[72] = (uint8_t)(length & 0xFF);
    start_data[73] = (uint8_t)((length >> 8) & 0xFF);
    start_data[74] = (uint8_t)((length >> 16) & 0xFF);
    start_data[75] = (uint8_t)((length >> 24) & 0xFF);
    uint32_t checksum = 0;
    for (uint32_t i = offset; i < offset + length; i++)
        checksum += data_bytes[i];
    start_data[76] = (uint8_t)(checksum & 0xFF);
    start_data[77] = (uint8_t)((checksum >> 8) & 0xFF);
    start_data[78] = (uint8_t)((checksum >> 16) & 0xFF);
    start_data[79] = (uint8_t)((checksum >> 24) & 0xFF);

    sprd_packet_t p = {0};
    int rc = sprd_client_send_and_receive(f->client, SPRD_CMD_START_DATA, start_data, 80, &p);
    if (rc != SPRD_OK) { free(data_bytes); return rc; }
    if (p.type != SPRD_REP_ACK) {
        sprd_packet_free(&p);
        free(data_bytes);
        return SPRD_ERR_UNEXPECTED_RESPONSE;
    }
    sprd_packet_free(&p);

    uint16_t block_size = f->per_block_size;
    for (uint32_t now_offset = 0; now_offset < length;) {
        uint32_t now_size = length - now_offset;
        if (now_size > block_size)
            now_size = block_size;
        rc = sprd_client_send_and_receive(f->client, SPRD_CMD_MIDST_DATA,
                                          data_bytes + now_offset, now_size, &p);
        if (rc != SPRD_OK) { free(data_bytes); return rc; }
        if (p.type != SPRD_REP_ACK) {
            sprd_packet_free(&p);
            free(data_bytes);
            return SPRD_ERR_UNEXPECTED_RESPONSE;
        }
        sprd_packet_free(&p);
        now_offset += now_size;
        if (f->progress_cb)
            f->progress_cb((int)((double)now_offset / length * f->percentage), f->ud);
    }
    rc = sprd_client_send_and_receive(f->client, SPRD_CMD_END_DATA, NULL, 0, &p);
    if (rc != SPRD_OK) { free(data_bytes); return rc; }
    if (p.type != SPRD_REP_ACK) {
        sprd_packet_free(&p);
        free(data_bytes);
        return SPRD_ERR_UNEXPECTED_RESPONSE;
    }
    sprd_packet_free(&p);
    free(data_bytes);
    return SPRD_OK;
}

int sprd_flash_write_partition(sprd_flash_t *f, const char *part_name,
                               const uint8_t *data, size_t len)
{
    if (strstr(part_name, "runtimenv")) {
        flash_log(f, "检测到runtimenv分区，执行擦除");
        return sprd_flash_erase_partition(f, part_name, 40000);
    }
    if (strstr(part_name, "calinv"))
        return SPRD_OK;
    flash_log(f, "开始写入%s分区", part_name);
    if (strstr(part_name, "fixnv1"))
        return write_partition_nv(f, part_name, data, len);

    uint8_t req[80];
    size_t req_len;
    make_select_partition_request(part_name, len, req, &req_len);
    sprd_packet_t p = {0};
    int rc = sprd_client_send_and_receive(f->client, SPRD_CMD_START_DATA, req, req_len, &p);
    if (rc != SPRD_OK)
        return rc;
    if (p.type != SPRD_REP_ACK) {
        sprd_packet_free(&p);
        return SPRD_ERR_UNEXPECTED_RESPONSE;
    }
    sprd_packet_free(&p);

    uint16_t block_size = f->per_block_size;
    size_t now_offset = 0;
    while (now_offset < len) {
        size_t now_size = len - now_offset;
        if (now_size > block_size)
            now_size = block_size;
        rc = sprd_client_send_and_receive(f->client, SPRD_CMD_MIDST_DATA,
                                          data + now_offset, now_size, &p);
        if (rc != SPRD_OK)
            return rc;
        if (p.type != SPRD_REP_ACK) {
            sprd_packet_free(&p);
            return SPRD_ERR_UNEXPECTED_RESPONSE;
        }
        sprd_packet_free(&p);
        f->now_bytes += now_size;
        now_offset += now_size;
        if (f->progress_cb)
            f->progress_cb((int)((double)now_offset / len * f->percentage), f->ud);
    }
    rc = sprd_client_send_and_receive(f->client, SPRD_CMD_END_DATA, NULL, 0, &p);
    if (rc != SPRD_OK)
        return rc;
    if (p.type != SPRD_REP_ACK) {
        sprd_packet_free(&p);
        return SPRD_ERR_UNEXPECTED_RESPONSE;
    }
    sprd_packet_free(&p);
    flash_log(f, "%s分区写入完毕", part_name);
    return SPRD_OK;
}

/* 读-改-写：读出整个分区，在 offset 处覆盖 data，写回 */
int sprd_flash_write_partition_patch(sprd_flash_t *f, const char *part_name,
                                     const uint8_t *data, size_t len, uint64_t offset)
{
    if (!sprd_flash_check_partition_exist(f, part_name))
        return SPRD_ERR_PARTITION_NOT_FOUND;
    uint64_t part_size = sprd_flash_get_partition_size(f, part_name);
    if (part_size == 0)
        return SPRD_ERR_GENERIC;
    if (offset + len > part_size)
        return SPRD_ERR_INVALID_ARG;

    uint8_t *buf = NULL;
    size_t buf_len = 0;
    int rc = sprd_flash_read_partition(f, part_name, part_size, 0, &buf, &buf_len);
    if (rc != SPRD_OK)
        return rc;
    memcpy(buf + offset, data, len);
    rc = sprd_flash_write_partition(f, part_name, buf, buf_len);
    free(buf);
    return rc;
}

/* 免校验写：临时把分区改名为 skip_verify */
int sprd_flash_write_partition_without_verify(sprd_flash_t *f, const char *part_name,
                                              sprd_partition_t *parts, int count,
                                              const uint8_t *data, size_t len, uint64_t offset)
{
    if (strcmp(part_name, "splloader") == 0 || strcmp(part_name, "ubipac") == 0 ||
        strcmp(part_name, "sml") == 0)
        return SPRD_OK;

    sprd_partition_t *temp = malloc(sizeof(sprd_partition_t) * (size_t)count);
    if (!temp)
        return SPRD_ERR_OUT_OF_MEMORY;
    memcpy(temp, parts, sizeof(sprd_partition_t) * (size_t)count);

    int idx = -1;
    for (int i = 0; i < count; i++) {
        if (strcmp(temp[i].name, part_name) == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        free(temp);
        return SPRD_ERR_PARTITION_NOT_FOUND;
    }
    snprintf(temp[idx].name, sizeof(temp[idx].name), "skip_verify");

    int rc = sprd_flash_repartition(f, temp, count);
    if (rc != SPRD_OK) {
        free(temp);
        return rc;
    }
    if (offset == 0)
        rc = sprd_flash_write_partition(f, "skip_verify", data, len);
    else
        rc = sprd_flash_write_partition_patch(f, "skip_verify", data, len, offset);
    int rc2 = sprd_flash_repartition(f, parts, count); /* 恢复（尽力） */
    free(temp);
    if (rc != SPRD_OK)
        return rc;
    return rc2;
}

/* ================= ReadPartition ================= */
int sprd_flash_read_partition(sprd_flash_t *f, const char *part_name,
                              uint64_t size, uint64_t offset,
                              uint8_t **out, size_t *out_len)
{
    if (!out || !out_len)
        return SPRD_ERR_INVALID_ARG;
    *out = NULL;
    *out_len = 0;

    if (!sprd_flash_check_partition_exist(f, part_name))
        return SPRD_ERR_PARTITION_NOT_FOUND;

    char name[SPRD_PART_NAME_MAX + 1];
    snprintf(name, sizeof(name), "%s", part_name);

    uint16_t origin_block = f->per_block_size;
    if (strcmp(name, "splloader") == 0 || strcmp(name, "ubipac") == 0 ||
        strcmp(name, "uboot") == 0 || strcmp(name, "sml") == 0 ||
        strcmp(name, "trustos") == 0)
        f->per_block_size = 0x1000;
    for (char *c = name; *c; c++)
        if (*c == '1') *c = '2'; /* fixnv1 → fixnv2（全部） */

    bool use64 = (size >> 32) != 0;
    uint8_t req[80];
    size_t req_len;
    make_select_partition_request(name, (uint32_t)size, req, &req_len); /* 原库同步版截断为 32 位 */

    sprd_packet_t p = {0};
    int rc = sprd_client_send_and_receive(f->client, SPRD_CMD_READ_START, req, req_len, &p);
    if (rc != SPRD_OK)
        goto out;
    if (p.type != SPRD_REP_ACK) {
        rc = SPRD_ERR_UNEXPECTED_RESPONSE;
        sprd_packet_free(&p);
        goto out;
    }
    sprd_packet_free(&p);

    flash_log(f, "开始读取%s分区", part_name);

    uint8_t *buf = malloc(size ? (size_t)size : 1);
    if (!buf) { rc = SPRD_ERR_OUT_OF_MEMORY; goto out; }
    size_t written = 0;

    for (uint64_t now_offset = offset; now_offset < size;) {
        uint64_t remain = size - now_offset;
        uint32_t now_read_size = remain > f->per_block_size ? f->per_block_size : (uint32_t)remain;
        uint8_t rreq[12];
        size_t rreq_len;
        make_read_partition_request(now_read_size, now_offset, use64, rreq, &rreq_len);
        rc = sprd_client_send_and_receive(f->client, SPRD_CMD_READ_MIDST, rreq, rreq_len, &p);
        if (rc != SPRD_OK) {
            free(buf);
            goto out;
        }
        if (p.type != SPRD_REP_READ_FLASH) {
            sprd_packet_free(&p);
            free(buf);
            rc = SPRD_ERR_UNEXPECTED_RESPONSE;
            goto out;
        }
        size_t to_copy = p.len;
        if (to_copy > remain)
            to_copy = (size_t)remain;
        memcpy(buf + written, p.data, to_copy);
        written += to_copy;
        sprd_packet_free(&p);
        f->now_bytes += now_read_size;
        now_offset += now_read_size;
        if (f->progress_cb)
            f->progress_cb((int)((double)now_offset / size * f->percentage), f->ud);
    }

    rc = sprd_client_send_and_receive(f->client, SPRD_CMD_READ_END, NULL, 0, &p);
    if (rc != SPRD_OK) {
        free(buf);
        goto out;
    }
    if (p.type != SPRD_REP_ACK) {
        sprd_packet_free(&p);
        free(buf);
        rc = SPRD_ERR_UNEXPECTED_RESPONSE;
        goto out;
    }
    sprd_packet_free(&p);
    *out = buf;
    *out_len = written;
    rc = SPRD_OK;
    flash_log(f, "%s分区读取完毕", part_name);

out:
    f->per_block_size = origin_block;
    return rc;
}

int sprd_flash_read_partition_to_file(sprd_flash_t *f, const char *part_name,
                                      const char *path, uint64_t size, uint64_t offset)
{
    uint8_t *buf = NULL;
    size_t buf_len = 0;
    int rc = sprd_flash_read_partition(f, part_name, size, offset, &buf, &buf_len);
    if (rc != SPRD_OK)
        return rc;
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        free(buf);
        return SPRD_ERR_FILE;
    }
    size_t written = fwrite(buf, 1, buf_len, fp);
    fclose(fp);
    free(buf);
    return written == buf_len ? SPRD_OK : SPRD_ERR_FILE;
}

/* ================= GetPartitions ================= */
int sprd_flash_get_partitions(sprd_flash_t *f,
                              sprd_partition_t **parts_out, int *count_out,
                              sprd_get_partitions_method_t *method_out,
                              sprd_get_partitions_method_t method)
{
    if (!parts_out || !count_out)
        return SPRD_ERR_INVALID_ARG;
    *parts_out = NULL;
    *count_out = 0;

    if (sprd_flash_check_partition_exist(f, "ubipac")) {
        flash_log(f, "检测到设备为nand机型");
        method = SPRD_GET_PART_TRAVERSE_COMMON;
    }

    sprd_partition_t *parts = NULL;
    int count = 0;
    int rc = SPRD_OK;

    switch (method) {
    case SPRD_GET_PART_CONVERT_EXT_TABLE: {
        if (!sprd_flash_check_partition_exist(f, "user_partition")) {
            method = SPRD_GET_PART_SEND_READ_PACKET;
            goto send_read_packet;
        }
        flash_log(f, "尝试使用方法一获取分区表");
        uint8_t *buf = NULL;
        size_t buf_len = 0;
        rc = sprd_flash_read_partition(f, "user_partition", 32 * 1024, 0, &buf, &buf_len);
        if (rc == SPRD_OK && buf_len > 0) {
            sprd_partition_t *efi_parts = NULL;
            int efi_count = 0;
            rc = sprd_efi_get_partitions(buf, buf_len, &efi_parts, &efi_count);
            free(buf);
            if (rc == SPRD_OK && efi_count > 0) {
                /* 插入 splloader 到首位 */
                parts = malloc(sizeof(sprd_partition_t) * (size_t)(efi_count + 1));
                if (!parts) {
                    free(efi_parts);
                    return SPRD_ERR_OUT_OF_MEMORY;
                }
                snprintf(parts[0].name, sizeof(parts[0].name), "splloader");
                parts[0].size = sprd_flash_get_partition_size(f, "splloader");
                parts[0].indices_to_mb = 20;
                memcpy(parts + 1, efi_parts, sizeof(sprd_partition_t) * (size_t)efi_count);
                free(efi_parts);
                count = efi_count + 1;
                break;
            }
            flash_log(f, "方法一获取失败");
            method = SPRD_GET_PART_SEND_READ_PACKET;
            goto send_read_packet;
        }
        flash_log(f, "方法一获取失败");
        method = SPRD_GET_PART_SEND_READ_PACKET;
        goto send_read_packet;
    }

    case SPRD_GET_PART_SEND_READ_PACKET:
    send_read_packet: {
        flash_log(f, "尝试使用方法二获取分区表");
        sprd_packet_t p = {0};
        rc = sprd_client_send_and_receive(f->client, SPRD_CMD_READ_PARTITION, NULL, 0, &p);
        if (rc == SPRD_OK && p.type == SPRD_REP_READ_PARTITION) {
            int indices = 10;
            const size_t item = 36 * 2 + 4; /* 72B 名 + 4B size */
            int item_count = (int)(p.len / item);
            if (item_count > 0) {
                for (int i = 0; i < item_count; i++) {
                    uint32_t sz = (uint32_t)(p.data[i * item + 72] |
                                             p.data[i * item + 73] << 8 |
                                             p.data[i * item + 74] << 16 |
                                             p.data[i * item + 75] << 24);
                    while ((sz >> indices) == 0 && indices > 0)
                        indices--;
                }
            }
            parts = malloc(sizeof(sprd_partition_t) * (size_t)(item_count + 1));
            if (!parts) {
                sprd_packet_free(&p);
                return SPRD_ERR_OUT_OF_MEMORY;
            }
            snprintf(parts[0].name, sizeof(parts[0].name), "splloader");
            parts[0].size = sprd_flash_get_partition_size(f, "splloader");
            parts[0].indices_to_mb = 20;
            count = 1;
            for (int i = 0; i < item_count; i++) {
                /* UTF-16LE 名 → ASCII */
                size_t n = 0;
                for (int j = 0; j < 36; j++) {
                    uint16_t ch = (uint16_t)(p.data[i * item + j * 2] | p.data[i * item + j * 2 + 1] << 8);
                    if (ch == 0)
                        break;
                    if (ch < 0x80 && n < SPRD_PART_NAME_MAX)
                        parts[count].name[n++] = (char)ch;
                }
                parts[count].name[n] = 0;
                parts[count].size = (uint32_t)(p.data[i * item + 72] |
                                               p.data[i * item + 73] << 8 |
                                               p.data[i * item + 74] << 16 |
                                               p.data[i * item + 75] << 24);
                parts[count].indices_to_mb = indices;
                count++;
            }
            sprd_packet_free(&p);
            break;
        }
        if (rc == SPRD_OK)
            flash_log(f, "方法二获取失败：0x%04X", p.type);
        sprd_packet_free(&p);
        method = SPRD_GET_PART_TRAVERSE_COMMON;
        goto traverse_common;
    }

    case SPRD_GET_PART_TRAVERSE_COMMON:
    traverse_common: {
        flash_log(f, "使用兼容性方法获取分区表");
        int cap = 0;
        for (int i = 0; sprd_common_partitions[i]; i++)
            cap++;
        parts = malloc(sizeof(sprd_partition_t) * (size_t)cap);
        if (!parts)
            return SPRD_ERR_OUT_OF_MEMORY;
        count = 0;
        for (int i = 0; sprd_common_partitions[i]; i++) {
            const char *pn = sprd_common_partitions[i];
            if (sprd_flash_check_partition_exist(f, pn)) {
                snprintf(parts[count].name, sizeof(parts[count].name), "%s", pn);
                parts[count].size = sprd_flash_get_partition_size(f, pn);
                parts[count].indices_to_mb = 20;
                count++;
            }
        }
        break;
    }
    default:
        return SPRD_ERR_INVALID_ARG;
    }

    *parts_out = parts;
    *count_out = count;
    if (method_out)
        *method_out = method;
    return SPRD_OK;
}

/* ================= Repartition ================= */
int sprd_flash_repartition(sprd_flash_t *f, sprd_partition_t *parts, int count)
{
    int start = 0;
    if (count > 0 && strcmp(parts[0].name, "splloader") == 0)
        start = 1;

    size_t total = 0;
    int valid_count = 0;
    for (int i = start; i < count; i++) {
        if (strlen(parts[i].name) > 35) {
            flash_log(f, "分区%s名称过长，无法重新分区", parts[i].name);
            continue;
        }
        valid_count++;
    }
    total = (size_t)valid_count * (36 * 2 + 4);
    if (total == 0)
        return SPRD_ERR_INVALID_ARG;

    uint8_t *data = calloc(1, total);
    if (!data)
        return SPRD_ERR_OUT_OF_MEMORY;

    size_t pos = 0;
    for (int i = start; i < count; i++) {
        if (strlen(parts[i].name) > 35)
            continue;
        uint64_t size_val = (strcmp(parts[i].name, "userdata") == 0)
                                ? 0xFFFFFFFFULL
                                : (parts[i].size >> parts[i].indices_to_mb);
        utf16le_from_ascii(parts[i].name, data + pos, 72);
        data[pos + 72] = (uint8_t)(size_val & 0xFF);
        data[pos + 73] = (uint8_t)((size_val >> 8) & 0xFF);
        data[pos + 74] = (uint8_t)((size_val >> 16) & 0xFF);
        data[pos + 75] = (uint8_t)((size_val >> 24) & 0xFF);
        pos += 76;
    }

    sprd_packet_t p = {0};
    int rc = sprd_client_send_and_receive(f->client, SPRD_CMD_REPARTITION, data, total, &p);
    free(data);
    if (rc != SPRD_OK)
        return rc;
    if (p.type != SPRD_REP_ACK) {
        sprd_packet_free(&p);
        return SPRD_ERR_UNEXPECTED_RESPONSE;
    }
    sprd_packet_free(&p);
    return SPRD_OK;
}

/* ================= XML 分区表 ================= */
int sprd_partitions_save_xml(const sprd_partition_t *parts, int count, const char *path)
{
    FILE *fp = fopen(path, "w");
    if (!fp)
        return SPRD_ERR_FILE;
    fprintf(fp, "<Partitions>\n");
    for (int i = 0; i < count; i++) {
        if (strcmp(parts[i].name, "splloader") == 0)
            continue;
        if (strcmp(parts[i].name, "userdata") == 0)
            fprintf(fp, "  <Partition id=\"%s\" size=\"0xFFFFFFFF\"/>\n", parts[i].name);
        else {
            uint64_t mb = (parts[i].size + (1ULL << parts[i].indices_to_mb) - 1)
                          >> parts[i].indices_to_mb;
            fprintf(fp, "  <Partition id=\"%s\" size=\"%llu\"/>\n",
                    parts[i].name, (unsigned long long)mb);
        }
    }
    fprintf(fp, "</Partitions>\n");
    fclose(fp);
    return SPRD_OK;
}

int sprd_partitions_load_xml(const char *path, sprd_partition_t **parts_out, int *count_out)
{
    FILE *fp = fopen(path, "r");
    if (!fp)
        return SPRD_ERR_FILE;
    fseek(fp, 0, SEEK_END);
    long flen = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char *content = malloc((size_t)flen + 1);
    if (!content) {
        fclose(fp);
        return SPRD_ERR_OUT_OF_MEMORY;
    }
    size_t rd = fread(content, 1, (size_t)flen, fp);
    content[rd] = 0;
    fclose(fp);

    int cap = 64, count = 0;
    sprd_partition_t *parts = malloc(sizeof(sprd_partition_t) * (size_t)cap);
    if (!parts) {
        free(content);
        return SPRD_ERR_OUT_OF_MEMORY;
    }

    const char *p = content;
    while ((p = strstr(p, "<Partition")) != NULL) {
        p += strlen("<Partition");
        const char *id = strstr(p, "id=\"");
        const char *sz = strstr(p, "size=\"");
        if (id && sz) {
            id += 4;
            sz += 6;
            const char *id_end = strchr(id, '"');
            const char *sz_end = strchr(sz, '"');
            if (id_end && sz_end) {
                if (count >= cap) {
                    cap *= 2;
                    sprd_partition_t *np = realloc(parts, sizeof(sprd_partition_t) * (size_t)cap);
                    if (!np) { free(parts); free(content); return SPRD_ERR_OUT_OF_MEMORY; }
                    parts = np;
                }
                size_t nlen = (size_t)(id_end - id);
                if (nlen > SPRD_PART_NAME_MAX)
                    nlen = SPRD_PART_NAME_MAX;
                memcpy(parts[count].name, id, nlen);
                parts[count].name[nlen] = 0;
                char sval[64];
                size_t slen = (size_t)(sz_end - sz);
                if (slen >= sizeof(sval)) slen = sizeof(sval) - 1;
                memcpy(sval, sz, slen);
                sval[slen] = 0;
                uint64_t sz = sprd_string_to_size(sval);
                if (strcmp(parts[count].name, "userdata") == 0) {
                    /* userdata 特例：0xFFFFFFFF 原样保留 */
                    parts[count].size = sz;
                } else {
                    /* XML 中 size 为 MB 数 → 换算为字节 */
                    parts[count].size = sz << 20;
                }
                parts[count].indices_to_mb = 20;
                count++;
            }
        }
    }
    free(content);
    *parts_out = parts;
    *count_out = count;
    return SPRD_OK;
}

/* ================= StringToSize ================= */
uint64_t sprd_string_to_size(const char *s)
{
    if (!s || !s[0])
        return 0;
    while (*s == ' ' || *s == '\t') s++;
    if (strncasecmp(s, "0x", 2) == 0) {
        char *end = NULL;
        uint64_t v = strtoull(s + 2, &end, 16);
        return v;
    }
    char num[64];
    size_t i = 0;
    while (isdigit((unsigned char)s[i]) && i < sizeof(num) - 1) {
        num[i] = s[i];
        i++;
    }
    num[i] = 0;
    uint64_t number = strtoull(num, NULL, 10);
    const char *unit = s + i;
    uint64_t mult = 1;
    if (strcasecmp(unit, "B") == 0 || unit[0] == 0) mult = 1ULL;
    else if (strcasecmp(unit, "K") == 0 || strcasecmp(unit, "KB") == 0) mult = 1024ULL;
    else if (strcasecmp(unit, "M") == 0 || strcasecmp(unit, "MB") == 0) mult = 1024ULL * 1024;
    else if (strcasecmp(unit, "G") == 0 || strcasecmp(unit, "GB") == 0) mult = 1024ULL * 1024 * 1024;
    else if (strcasecmp(unit, "T") == 0 || strcasecmp(unit, "TB") == 0) mult = 1024ULL * 1024 * 1024 * 1024;
    return number * mult;
}

/* ================= ChangeDiagnosticMode ================= */
static bool is_in_download_mode(const uint8_t *bytes, size_t len)
{
    if (len < 6)
        return false;
    uint8_t t = bytes[2];
    return t == (uint8_t)SPRD_REP_VER || t == (uint8_t)SPRD_REP_VERIFY_ERROR ||
           t == (uint8_t)SPRD_REP_UNSUPPORTED_COMMAND;
}

int sprd_flash_change_diag_mode(sprd_flash_t *f,
                                sprd_diag_method_t method, sprd_diag_mode_t mode_to,
                                int wait_timeout_ms)
{
    static const uint8_t autodloader_packet[] = {
        0x7e, 0, 0, 0, 0, 0x20, 0,
        0x68, 0, 0x41, 0x54, 0x2b, 0x53, 0x50, 0x52, 0x45
        , 0x46, 0x3d, 0x22, 0x41, 0x55, 0x54, 0x4f,
        0x44, 0x4c, 0x4f, 0x41, 0x44, 0x45, 0x52, 0x22,
        0xd, 0xa, 0x7e
    };
    uint8_t first_packet[10] = { 0x7e, 0, 0, 0, 0, 8, 0, 0xfe, 0, 0x7e };
    first_packet[8] = (method == SPRD_DIAG_COMMON) ? 0x82
                                                   : (uint8_t)(0x80 + (uint8_t)mode_to);

    sprd_transport_t *t = sprd_client_get_transport(f->client);

    flash_log(f, "尝试发送0x%02x包", first_packet[8]);
    uint8_t *recv = NULL;
    size_t recv_len = 0;
    int rc = sprd_client_send_bytes_and_receive_bytes(f->client, first_packet,
                                                      sizeof(first_packet), &recv, &recv_len);
    if (rc != SPRD_OK)
        return rc;
    if (is_in_download_mode(recv, recv_len)) {
        free(recv);
        return SPRD_OK; /* 已在 diag 模式 */
    }
    free(recv);

    /* 等待设备断开，重新连接 */
    flash_log(f, "等待设备连接中");
    rc = sprd_transport_wait_gone(t, wait_timeout_ms);
    if (rc != SPRD_OK)
        return rc;
    rc = sprd_transport_reopen(t, wait_timeout_ms);
    if (rc != SPRD_OK)
        return rc;

    bool orig_crc = sprd_client_get_use_crc(f->client);
    sprd_client_set_use_crc(f->client, true);

    if (method != SPRD_DIAG_CUSTOM_ONE_TIME) {
        /* 编码 CONNECT 包并发送（对应 SendPacketAndReceiveBytes） */
        uint8_t encoded[SPRD_MAX_PACKET];
        size_t elen;
        rc = sprd_hdlc_encode(SPRD_CMD_CONNECT, NULL, 0,
                              sprd_client_get_transcode(f->client), true,
                              encoded, sizeof(encoded), &elen);
        if (rc == SPRD_OK)
            rc = sprd_client_send_bytes_and_receive_bytes(f->client, encoded, elen,
                                                          &recv, &recv_len);
        if (rc == SPRD_OK && is_in_download_mode(recv, recv_len)) {
            /* autod 判断: type==VER && data 含 "autod" */
            if (recv_len >= 6 && recv[2] == (uint8_t)SPRD_REP_VER) {
                size_t lo = 5, hi = recv_len > 8 ? recv_len - 8 : 5;
                for (size_t i = lo; i + 4 < hi; i++) {
                    if (strncasecmp((char *)recv + i, "autod", 5) == 0) {
                        f->is_sprd4_after_diag = true;
                        break;
                    }
                }
            }
            free(recv);
            return SPRD_OK;
        }
        free(recv);
        /* 超时/失败均继续（对应 catch TimeoutException） */
    }

    sprd_client_set_use_crc(f->client, orig_crc);

    if (mode_to == SPRD_DIAG_DL && method == SPRD_DIAG_COMMON) {
        flash_log(f, "尝试发送autod包");
        rc = sprd_client_send_bytes_and_receive_bytes(f->client, autodloader_packet,
                                                      sizeof(autodloader_packet),
                                                      &recv, &recv_len);
        free(recv);
        if (rc != SPRD_OK && rc != SPRD_ERR_TIMEOUT)
            return rc;
        rc = sprd_transport_wait_gone(t, wait_timeout_ms);
        if (rc != SPRD_OK)
            return rc;
        rc = sprd_transport_reopen(t, wait_timeout_ms);
        if (rc != SPRD_OK)
            return rc;
    }
    return SPRD_OK;
}

/* ================= 流水线极速读写（对应 C# WritePartitionAsync / ReadPartitionCustomizeAsync） ================= */
#define SPRD_PIPELINE_WINDOW 20

void sprd_flash_cancel(sprd_flash_t *f)
{
    if (f)
        f->cancel = 1;
}

int sprd_flash_write_partition_pipeline(sprd_flash_t *f, const char *part_name,
                                        const uint8_t *data, size_t len)
{
    f->cancel = 0;
    if (strstr(part_name, "runtimenv")) {
        flash_log(f, "检测到runtimenv分区，执行擦除");
        return sprd_flash_erase_partition(f, part_name, 40000);
    }
    if (strstr(part_name, "calinv"))
        return SPRD_OK;
    if (strstr(part_name, "fixnv1"))
        return sprd_flash_write_partition(f, part_name, data, len);

    flash_log(f, "开始写入%s分区（流水线极速写入中）", part_name);
    uint8_t req[80];
    size_t req_len;
    make_select_partition_request(part_name, len, req, &req_len);
    sprd_packet_t p = {0};
    int rc = sprd_client_send_and_receive(f->client, SPRD_CMD_START_DATA, req, req_len, &p);
    if (rc != SPRD_OK)
        return rc;
    if (p.type != SPRD_REP_ACK) {
        sprd_packet_free(&p);
        return SPRD_ERR_UNEXPECTED_RESPONSE;
    }
    sprd_packet_free(&p);

    uint16_t blocksize = f->per_block_size;
    uint64_t data_len = len;
    int nblocks = (int)((data_len + blocksize - 1) / blocksize);

    int sent = 0;
    for (; sent < nblocks && sent < SPRD_PIPELINE_WINDOW; sent++) {
        size_t off = (size_t)sent * blocksize;
        size_t sz = len - off > blocksize ? blocksize : len - off;
        rc = sprd_client_send_packet_only(f->client, SPRD_CMD_MIDST_DATA,
                                          data + off, sz);
        if (rc != SPRD_OK)
            return rc;
    }

    int received = 0;
    while (received < nblocks) {
        if (f->cancel)
            return SPRD_ERR_CANCELLED;
        rc = sprd_client_receive_packet_only(f->client, &p);
        if (rc != SPRD_OK)
            return rc;
        if (p.type != SPRD_REP_ACK) {
            sprd_packet_free(&p);
            return SPRD_ERR_UNEXPECTED_RESPONSE;
        }
        sprd_packet_free(&p);
        received++;
        if (sent < nblocks) {
            size_t off = (size_t)sent * blocksize;
            size_t sz = len - off > blocksize ? blocksize : len - off;
            rc = sprd_client_send_packet_only(f->client, SPRD_CMD_MIDST_DATA,
                                              data + off, sz);
            if (rc != SPRD_OK)
                return rc;
            sent++;
        }
        f->now_bytes += blocksize;
        if (f->progress_cb)
            f->progress_cb(received == nblocks ? (int)f->percentage
                           : (int)((double)received * blocksize / data_len * f->percentage),
                           f->ud);
    }

    rc = sprd_client_send_and_receive(f->client, SPRD_CMD_END_DATA, NULL, 0, &p);
    if (rc != SPRD_OK)
        return rc;
    if (p.type != SPRD_REP_ACK) {
        sprd_packet_free(&p);
        return SPRD_ERR_UNEXPECTED_RESPONSE;
    }
    sprd_packet_free(&p);
    flash_log(f, "%s分区写入完毕", part_name);
    return SPRD_OK;
}

int sprd_flash_read_partition_pipeline(sprd_flash_t *f, const char *part_name,
                                       uint64_t size, uint64_t offset,
                                       uint8_t **out, size_t *out_len)
{
    if (!out || !out_len)
        return SPRD_ERR_INVALID_ARG;
    *out = NULL;
    *out_len = 0;
    f->cancel = 0;

    if (!sprd_flash_check_partition_exist(f, part_name))
        return SPRD_ERR_PARTITION_NOT_FOUND;

    char name[SPRD_PART_NAME_MAX + 1];
    snprintf(name, sizeof(name), "%s", part_name);
    uint16_t origin_block = f->per_block_size;
    if (strcmp(name, "splloader") == 0 || strcmp(name, "ubipac") == 0 ||
        strcmp(name, "uboot") == 0 || strcmp(name, "sml") == 0 ||
        strcmp(name, "trustos") == 0)
        f->per_block_size = 0x1000;
    for (char *c = name; *c; c++)
        if (*c == '1') *c = '2'; /* fixnv1 → fixnv2（全部） */

    bool use64 = (size >> 32) != 0;
    uint8_t req[80];
    size_t req_len;
    /* C# async 版：READ_START 用 size + offset（64 位） */
    make_select_partition_request(name, size + offset, req, &req_len);

    sprd_packet_t p = {0};
    int rc = sprd_client_send_and_receive(f->client, SPRD_CMD_READ_START, req, req_len, &p);
    if (rc != SPRD_OK)
        goto out;
    if (p.type != SPRD_REP_ACK) {
        sprd_packet_free(&p);
        rc = SPRD_ERR_UNEXPECTED_RESPONSE;
        goto out;
    }
    sprd_packet_free(&p);
    flash_log(f, "开始读取%s分区（流水线极速读取中）", part_name);

    uint8_t *buf = malloc(size ? (size_t)size : 1);
    if (!buf) {
        rc = SPRD_ERR_OUT_OF_MEMORY;
        goto out;
    }
    size_t written = 0;

    uint64_t total = size + offset;
    uint16_t blocksize = f->per_block_size;
    int nblocks = (int)((total - offset + blocksize - 1) / blocksize);

    int sent = 0;
    for (; sent < nblocks && sent < SPRD_PIPELINE_WINDOW; sent++) {
        uint64_t i = offset + (uint64_t)sent * blocksize;
        uint32_t now_size = (uint32_t)((total - i) > blocksize ? blocksize : total - i);
        uint8_t rreq[12];
        size_t rreq_len;
        make_read_partition_request(now_size, i, use64, rreq, &rreq_len);
        rc = sprd_client_send_packet_only(f->client, SPRD_CMD_READ_MIDST, rreq, rreq_len);
        if (rc != SPRD_OK) {
            free(buf);
            goto out;
        }
    }

    int received = 0;
    while (received < nblocks && written < (size_t)size) {
        if (f->cancel) {
            free(buf);
            rc = SPRD_ERR_CANCELLED;
            goto out;
        }
        rc = sprd_client_receive_packet_only(f->client, &p);
        if (rc != SPRD_OK) {
            free(buf);
            goto out;
        }
        if (p.type != SPRD_REP_READ_FLASH) {
            sprd_packet_free(&p);
            free(buf);
            rc = SPRD_ERR_UNEXPECTED_RESPONSE;
            goto out;
        }
        size_t to_copy = p.len;
        if (to_copy > (size_t)(size - written))
            to_copy = (size_t)(size - written);
        memcpy(buf + written, p.data, to_copy);
        written += to_copy;
        sprd_packet_free(&p);
        received++;

        if (sent < nblocks) {
            uint64_t i = offset + (uint64_t)sent * blocksize;
            uint32_t now_size = (uint32_t)((total - i) > blocksize ? blocksize : total - i);
            uint8_t rreq[12];
            size_t rreq_len;
            make_read_partition_request(now_size, i, use64, rreq, &rreq_len);
            rc = sprd_client_send_packet_only(f->client, SPRD_CMD_READ_MIDST, rreq, rreq_len);
            if (rc != SPRD_OK) {
                free(buf);
                goto out;
            }
            sent++;
        }
        f->now_bytes += to_copy;
        if (f->progress_cb)
            f->progress_cb((int)((double)written / size * f->percentage), f->ud);
    }

    rc = sprd_client_send_and_receive(f->client, SPRD_CMD_READ_END, NULL, 0, &p);
    if (rc != SPRD_OK) {
        free(buf);
        goto out;
    }
    if (p.type != SPRD_REP_ACK) {
        sprd_packet_free(&p);
        free(buf);
        rc = SPRD_ERR_UNEXPECTED_RESPONSE;
        goto out;
    }
    sprd_packet_free(&p);
    *out = buf;
    *out_len = written;
    rc = SPRD_OK;
    flash_log(f, "读取%s分区结束,大小：%llu,偏移量:%llu", part_name,
              (unsigned long long)size, (unsigned long long)offset);

out:
    f->per_block_size = origin_block;
    return rc;
}

/* 免校验流水线写（skip_verify 改名机制） */
int sprd_flash_write_partition_without_verify_pipeline(sprd_flash_t *f, const char *part_name,
                                                       sprd_partition_t *parts, int count,
                                                       const uint8_t *data, size_t len)
{
    if (strcmp(part_name, "splloader") == 0 || strcmp(part_name, "ubipac") == 0 ||
        strcmp(part_name, "sml") == 0)
        return SPRD_OK;

    sprd_partition_t *temp = malloc(sizeof(sprd_partition_t) * (size_t)count);
    if (!temp)
        return SPRD_ERR_OUT_OF_MEMORY;
    memcpy(temp, parts, sizeof(sprd_partition_t) * (size_t)count);
    int idx = -1;
    for (int i = 0; i < count; i++) {
        if (strcmp(temp[i].name, part_name) == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        free(temp);
        return SPRD_ERR_PARTITION_NOT_FOUND;
    }
    snprintf(temp[idx].name, sizeof(temp[idx].name), "skip_verify");

    int rc = sprd_flash_repartition(f, temp, count);
    if (rc != SPRD_OK) {
        free(temp);
        return rc;
    }
    /* C# async 版：改名后检查 skip_verify 存在再写 */
    bool ok = sprd_flash_check_partition_exist(f, "skip_verify");
    if (ok)
        rc = sprd_flash_write_partition_pipeline(f, "skip_verify", data, len);
    int rc2 = sprd_flash_repartition(f, parts, count); /* 恢复（尽力） */
    free(temp);
    if (!ok)
        return SPRD_ERR_PARTITION_NOT_FOUND;
    if (rc != SPRD_OK)
        return rc;
    return rc2;
}
