/*
 * sprd.h - SPRDClientCoreForLinux
 * C (libusb) 移植版 Unisoc(Spreadtrum) 设备通信库
 * 对应原 C# 项目 SPRDClientCore 的 API 集合
 */
#ifndef SPRD_H
#define SPRD_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================= 基础常量 ================= */
#define SPRD_HDLC_HEADER 0x7E
#define SPRD_HDLC_ESCAPE 0x7D
#define SPRD_MAX_PACKET  0xFFFF

/* ================= 错误码 ================= */
enum {
    SPRD_OK = 0,
    SPRD_ERR_GENERIC = -1,
    SPRD_ERR_TIMEOUT = -2,
    SPRD_ERR_BAD_PACKET = -3,
    SPRD_ERR_CHECKSUM = -4,
    SPRD_ERR_UNEXPECTED_RESPONSE = -5,
    SPRD_ERR_NO_DEVICE = -6,
    SPRD_ERR_IO = -7,
    SPRD_ERR_INVALID_ARG = -8,
    SPRD_ERR_NOT_SUPPORTED = -9,
    SPRD_ERR_PARTITION_NOT_FOUND = -10,
    SPRD_ERR_FILE = -11,
    SPRD_ERR_OUT_OF_MEMORY = -12,
    SPRD_ERR_CANCELLED = -13,
};
const char *sprd_strerror(int err);

/* ================= 阶段 ================= */
typedef enum {
    SPRD_STAGE_BROM = 0,
    SPRD_STAGE_FDL1 = 1,
    SPRD_STAGE_FDL2 = 2,
    SPRD_STAGE_SPRD3 = 3,
    SPRD_STAGE_SPRD4 = 4,
} sprd_stage_t;

/* ================= 命令 ================= */
typedef enum {
    /* Link Control */
    SPRD_CMD_CONNECT = 0x00,
    /* Data Download */
    SPRD_CMD_START_DATA = 0x01,
    SPRD_CMD_MIDST_DATA = 0x02,
    SPRD_CMD_END_DATA   = 0x03,
    SPRD_CMD_EXEC_DATA  = 0x04,
    SPRD_CMD_NORMAL_RESET = 0x05,
    SPRD_CMD_READ_FLASH = 0x06,
    SPRD_CMD_READ_CHIP_TYPE = 0x07,
    SPRD_CMD_READ_NVITEM = 0x08,
    SPRD_CMD_CHANGE_BAUD = 0x09,
    SPRD_CMD_ERASE_FLASH = 0x0A,
    SPRD_CMD_REPARTITION = 0x0B,
    SPRD_CMD_READ_FLASH_TYPE = 0x0C,
    SPRD_CMD_READ_FLASH_INFO = 0x0D,
    SPRD_CMD_READ_SECTOR_SIZE = 0x0F,
    SPRD_CMD_READ_START = 0x10,
    SPRD_CMD_READ_MIDST = 0x11,
    SPRD_CMD_READ_END   = 0x12,
    SPRD_CMD_KEEP_CHARGE = 0x13,
    SPRD_CMD_EXTTABLE   = 0x14,
    SPRD_CMD_READ_FLASH_UID = 0x15,
    SPRD_CMD_READ_SOFTSIM_EID = 0x16,
    SPRD_CMD_POWER_OFF  = 0x17,
    SPRD_CMD_CHECK_ROOT = 0x19,
    SPRD_CMD_UNLOCK_BOOTLOADER = 0x19,
    SPRD_CMD_READ_CHIP_UID = 0x1A,
    SPRD_CMD_LOCK_BOOTLOADER = 0x1A,
    SPRD_CMD_ENABLE_WRITE_FLASH = 0x1B,
    SPRD_CMD_ENABLE_SECUREBOOT = 0x1C,
    SPRD_CMD_IDENTIFY_START = 0x1D,
    SPRD_CMD_IDENTIFY_END = 0x1E,
    SPRD_CMD_READ_CU_REF = 0x1F,
    SPRD_CMD_READ_REFINFO = 0x20,
    SPRD_CMD_DISABLE_TRANSCODE = 0x21,
    SPRD_CMD_WRITE_DATETIME = 0x22,
    SPRD_CMD_CUST_DUMMY = 0x23,
    SPRD_CMD_READ_RF_TRANSCEIVER_TYPE = 0x24,
    SPRD_CMD_SET_DEBUGINFO = 0x25,
    SPRD_CMD_DDR_CHECK = 0x26,
    SPRD_CMD_SELF_REFRESH = 0x27,
    SPRD_CMD_WRITE_RAW_DATA_ENABLE = 0x28,
    SPRD_CMD_READ_NAND_BLOCK_INFO = 0x29,
    SPRD_CMD_SET_FIRST_MODE = 0x2A,
    SPRD_CMD_READ_PARTITION = 0x2D,
    SPRD_CMD_DLOAD_RAW_START = 0x31,
    SPRD_CMD_WRITE_FLUSH_DATA = 0x32,
    SPRD_CMD_DLOAD_RAW_START2 = 0x33,
    SPRD_CMD_READ_LOG = 0x35,
    SPRD_CMD_CHECK_BAUD = 0x7E,
    SPRD_CMD_END_PROCESS = 0x7F,

    /* 来自手机的响应 */
    SPRD_REP_ACK = 0x80,
    SPRD_REP_VER = 0x81,
    SPRD_REP_INVALID_CMD = 0x82,
    SPRD_REP_UNKNOWN_CMD = 0x83,
    SPRD_REP_OPERATION_FAILED = 0x84,
    SPRD_REP_NOT_SUPPORT_BAUDRATE = 0x85,
    SPRD_REP_DOWN_NOT_START = 0x86,
    SPRD_REP_DOWN_MULTI_START = 0x87,
    SPRD_REP_DOWN_EARLY_END = 0x88,
    SPRD_REP_DOWN_DEST_ERROR = 0x89,
    SPRD_REP_DOWN_SIZE_ERROR = 0x8A,
    SPRD_REP_VERIFY_ERROR = 0x8B,
    SPRD_REP_NOT_VERIFY = 0x8C,
    SPRD_PHONE_NOT_ENOUGH_MEMORY = 0x8D,
    SPRD_PHONE_WAIT_INPUT_TIMEOUT = 0x8E,
    SPRD_PHONE_SUCCEED = 0x8F,
    SPRD_PHONE_VALID_BAUDRATE = 0x90,
    SPRD_PHONE_REPEAT_CONTINUE = 0x91,
    SPRD_PHONE_REPEAT_BREAK = 0x92,
    SPRD_REP_READ_FLASH = 0x93,
    SPRD_REP_READ_CHIP_TYPE = 0x94,
    SPRD_REP_READ_NVITEM = 0x95,
    SPRD_REP_INCOMPATIBLE_PARTITION = 0x96,
    SPRD_REP_SIGN_VERIFY_ERROR = 0xA6,
    SPRD_REP_CHECK_ROOT_TRUE = 0xA7,
    SPRD_REP_READ_CHIP_UID = 0xAB,
    SPRD_REP_READ_PARTITION = 0xBA,
    SPRD_REP_READ_LOG = 0xBB,
    SPRD_REP_SET_BOOTLOADER_SUCCESS = 0xCC,
    SPRD_REP_UNSUPPORTED_COMMAND = 0xFE,
    SPRD_REP_LOG = 0xFF,
} sprd_cmd_t;

/* ================= DA 信息 ================= */
typedef struct {
    uint32_t dw_version;
    uint32_t b_disable_hdlc;   /* 0: HDLC 使能, 1: 禁用 */
    uint8_t  b_is_old_memory;
    uint8_t  b_support_raw_data;
    uint8_t  b_reserve[2];
    uint32_t dw_flush_size;    /* 单位 KB */
    uint32_t dw_storage_type;
    uint32_t dw_reserve[59];
} sprd_da_info_t;

/* ================= 分区 ================= */
#define SPRD_PART_NAME_MAX 36
typedef struct {
    char     name[SPRD_PART_NAME_MAX + 1];
    uint64_t size;
    int      indices_to_mb;
} sprd_partition_t;

/* 常见分区名列表（NULL 结尾） */
extern const char *const sprd_common_partitions[];

/* 获取分区表方法 */
typedef enum {
    SPRD_GET_PART_CONVERT_EXT_TABLE = 0,   /* 方法一: 读 user_partition 的 GPT */
    SPRD_GET_PART_SEND_READ_PACKET = 1,    /* 方法二: READ_PARTITION 包 */
    SPRD_GET_PART_TRAVERSE_COMMON = 2,     /* 方法三: 遍历常见分区名 */
} sprd_get_partitions_method_t;

/* ================= 校验和 ================= */
/*
 * SprdChecksum: 16-bit 和校验（跨段按 16-bit LE 连续求和，回卷取反，字节交换）
 * parts[i]/lens[i] 为分段输入
 */
uint16_t sprd_checksum(const uint8_t *const *parts, const size_t *lens, int nparts);
/* not_exchange_odd=true 时不做字节交换（原库内部用于特殊场景） */
uint16_t sprd_checksum_ex(bool not_exchange_odd, const uint8_t *const *parts, const size_t *lens, int nparts);
/* CRC16 (poly 0x1021, 逐位) */
uint16_t sprd_crc16(const uint8_t *const *parts, const size_t *lens, int nparts);
/* CRC16 NV (查表, Modbus 风格) */
uint16_t sprd_crc16nv(const uint8_t *data, size_t len);

/* ================= HDLC 编码 ================= */
/*
 * 编码一个 SPRD 协议包为 HDLC 帧 (0x7E ... 0x7E, 0x7D 转义)
 * type==0x7E 时输出单字节 {0x7E}
 */
int sprd_hdlc_encode(uint16_t type, const uint8_t *data, size_t len,
                     bool transcode, bool use_crc,
                     uint8_t *out, size_t out_cap, size_t *out_len);

/* ================= 传输层 (libusb) ================= */
typedef struct sprd_transport sprd_transport_t;

typedef struct {
    uint16_t vid;           /* 0 = 0x1782 (Spreadtrum/Unisoc) */
    uint16_t pid;           /* 0 = 任意 PID */
    const char *iface_desc; /* 接口描述子串（如 "SPRD U2S DIAG"/"U2S"/"DIAG"），NULL = 自动 */
    const char *serial;     /* USB 序列号匹配，NULL = 任意 */
    int timeout_ms;         /* 0 = 1000ms */
} sprd_transport_config_t;

sprd_transport_t *sprd_transport_open(const sprd_transport_config_t *cfg);
/* 确保 /dev/bus/usb 设备节点存在（Android chroot 无 udev 时必需），返回创建数 */
int sprd_transport_ensure_nodes(void);
void sprd_transport_close(sprd_transport_t *t);
int sprd_transport_write(sprd_transport_t *t, const uint8_t *data, size_t len);
int sprd_transport_read(sprd_transport_t *t, uint8_t *buf, size_t maxlen);
/* 等待当前设备从 USB 总线消失（踢 diag 模式用） */
int sprd_transport_wait_gone(sprd_transport_t *t, int timeout_ms);
/* 等待设备重新出现并重开（返回后句柄有效） */
int sprd_transport_reopen(sprd_transport_t *t, int timeout_ms);
void sprd_transport_set_timeout(sprd_transport_t *t, int ms);
int  sprd_transport_get_timeout(const sprd_transport_t *t);
const char *sprd_transport_last_error(const sprd_transport_t *t);
uint16_t sprd_transport_vid(const sprd_transport_t *t);
uint16_t sprd_transport_pid(const sprd_transport_t *t);
const char *sprd_transport_serial(const sprd_transport_t *t);

/* ================= 协议处理器 ================= */
typedef struct sprd_packet {
    uint16_t type;
    uint8_t *data;  /* malloc, 用 sprd_packet_free 释放 */
    size_t   len;
} sprd_packet_t;

typedef struct sprd_client sprd_client_t;

sprd_client_t *sprd_client_new(sprd_transport_t *t);
void sprd_client_free(sprd_client_t *c);
sprd_transport_t *sprd_client_get_transport(sprd_client_t *c);
void sprd_client_set_transcode(sprd_client_t *c, bool on);
void sprd_client_set_use_crc(sprd_client_t *c, bool on);
void sprd_client_set_timeout(sprd_client_t *c, int ms);
int  sprd_client_get_timeout(const sprd_client_t *c);
void sprd_client_set_verbose(sprd_client_t *c, bool on);
void sprd_client_set_log_cb(sprd_client_t *c, void (*cb)(const char *msg, void *ud), void *ud);
bool sprd_client_get_transcode(const sprd_client_t *c);
bool sprd_client_get_use_crc(const sprd_client_t *c);

/* 发送一包并接收响应（含重试/校验和切换/LOG 包跳过） */
int sprd_client_send_and_receive(sprd_client_t *c, uint16_t type,
                                 const uint8_t *data, size_t len,
                                 sprd_packet_t *out);
/* 只发送（不等待响应）——流水线预发用 */
int sprd_client_send_packet_only(sprd_client_t *c, uint16_t type,
                                 const uint8_t *data, size_t len);
/* 只接收一包（含重试/校验切换/LOG 跳过）——流水线收响应用 */
int sprd_client_receive_packet_only(sprd_client_t *c, sprd_packet_t *out);
/* 发送原始字节并接收原始字节（ChangeDiagnosticMode 用） */
int sprd_client_send_bytes_and_receive_bytes(sprd_client_t *c,
                                             const uint8_t *data, size_t len,
                                             uint8_t **out, size_t *out_len);
/* 发送原始字节并以标准包接收（含重试/校验切换/LOG 跳过） */
int sprd_client_send_bytes_and_receive_packet(sprd_client_t *c,
                                              const uint8_t *data, size_t len,
                                              sprd_packet_t *out);
void sprd_packet_free(sprd_packet_t *p);

/* ================= Flash 工具 ================= */
typedef struct sprd_flash sprd_flash_t;

/* 重置自定义模式 */
typedef enum {
    SPRD_RESET_FACTORY = 0,
    SPRD_RESET_RECOVERY = 1,
    SPRD_RESET_FASTBOOT = 2,
} sprd_reset_mode_t;

/* 活动槽位 */
typedef enum { SPRD_SLOT_A = 0, SPRD_SLOT_B = 1 } sprd_slot_t;

/* diag 模式切换 */
typedef enum {
    SPRD_DIAG_CUSTOM_ONE_TIME = 0,  /* 发一次包 */
    SPRD_DIAG_COMMON = 1,           /* to cali 发一次, to dl_diag 发两次 */
} sprd_diag_method_t;
typedef enum { SPRD_DIAG_CALI = 0, SPRD_DIAG_DL = 1 } sprd_diag_mode_t;

sprd_flash_t *sprd_flash_new(sprd_client_t *client);
void sprd_flash_free(sprd_flash_t *f);
sprd_client_t *sprd_flash_get_client(sprd_flash_t *f);
void sprd_flash_set_log_cb(sprd_flash_t *f, void (*cb)(const char *msg, void *ud), void *ud);
void sprd_flash_set_progress_cb(sprd_flash_t *f, void (*cb)(int percent, void *ud), void *ud);
void sprd_flash_set_status_cb(sprd_flash_t *f, void (*cb)(const char *status, void *ud), void *ud);
void sprd_flash_set_per_block_size(sprd_flash_t *f, uint16_t size);
uint16_t sprd_flash_get_per_block_size(const sprd_flash_t *f);
void sprd_flash_set_percentage(sprd_flash_t *f, double pct);
uint64_t sprd_flash_get_now_bytes(const sprd_flash_t *f);

int sprd_flash_connect(sprd_flash_t *f, bool is_reconnected,
                       sprd_stage_t *sprd_mode_out, sprd_stage_t *stage_out);
int sprd_flash_power_on(sprd_flash_t *f);
int sprd_flash_shutdown(sprd_flash_t *f);
int sprd_flash_set_bootloader_lock(sprd_flash_t *f, bool lock);
int sprd_flash_reset_to_custom_mode(sprd_flash_t *f, sprd_reset_mode_t mode);
int sprd_flash_set_active_slot(sprd_flash_t *f, sprd_slot_t slot);
int sprd_flash_set_dm_verity(sprd_flash_t *f, bool enable, sprd_partition_t *parts, int count);
int sprd_flash_send_file(sprd_flash_t *f, const char *path, uint32_t start_addr,
                         uint16_t per_block_size, bool send_end_data);
int sprd_flash_execute_and_connect(sprd_flash_t *f, sprd_stage_t stage,
                                   bool is_after_exec_addr, sprd_da_info_t *da_out);
int sprd_flash_get_da_info(const uint8_t *data, size_t len, sprd_da_info_t *out);
bool sprd_flash_check_partition_exist(sprd_flash_t *f, const char *part_name);
uint64_t sprd_flash_get_partition_size(sprd_flash_t *f, const char *part_name);
int sprd_flash_erase_partition(sprd_flash_t *f, const char *part_name, int timeout_ms);

/* 直接写分区（runtimenv=擦除, calinv=跳过, fixnv1=NV 特殊处理） */
int sprd_flash_write_partition(sprd_flash_t *f, const char *part_name,
                               const uint8_t *data, size_t len);
/* 读-改-写：读出整个分区，在 offset 处覆盖 data，写回 */
int sprd_flash_write_partition_patch(sprd_flash_t *f, const char *part_name,
                                     const uint8_t *data, size_t len, uint64_t offset);
/* 免校验写（将分区临时改名为 skip_verify 再写回原名） */
int sprd_flash_write_partition_without_verify(sprd_flash_t *f, const char *part_name,
                                              sprd_partition_t *parts, int count,
                                              const uint8_t *data, size_t len, uint64_t offset);
/* 读取分区到内存（malloc, *out 用 free 释放） */
int sprd_flash_read_partition(sprd_flash_t *f, const char *part_name,
                              uint64_t size, uint64_t offset,
                              uint8_t **out, size_t *out_len);
/* 流水线极速版（对应 C# WritePartitionAsync / ReadPartitionCustomizeAsync） */
int sprd_flash_write_partition_pipeline(sprd_flash_t *f, const char *part_name,
                                        const uint8_t *data, size_t len);
int sprd_flash_read_partition_pipeline(sprd_flash_t *f, const char *part_name,
                                       uint64_t size, uint64_t offset,
                                       uint8_t **out, size_t *out_len);
int sprd_flash_write_partition_without_verify_pipeline(sprd_flash_t *f, const char *part_name,
                                                       sprd_partition_t *parts, int count,
                                                       const uint8_t *data, size_t len);
/* 请求取消当前流水线操作（从回调/信号处理器中调用） */
void sprd_flash_cancel(sprd_flash_t *f);
int sprd_flash_read_partition_to_file(sprd_flash_t *f, const char *part_name,
                                      const char *path, uint64_t size, uint64_t offset);

/* 获取分区表（返回 malloc 数组，用 free 释放；splloader 已插入首位） */
int sprd_flash_get_partitions(sprd_flash_t *f,
                              sprd_partition_t **parts_out, int *count_out,
                              sprd_get_partitions_method_t *method_out,
                              sprd_get_partitions_method_t method);
/* 重新分区（parts 不含 splloader；userdata 特殊 0xFFFFFFFF） */
int sprd_flash_repartition(sprd_flash_t *f, sprd_partition_t *parts, int count);
/* 分区表 <-> XML */
int sprd_partitions_save_xml(const sprd_partition_t *parts, int count, const char *path);
int sprd_partitions_load_xml(const char *path, sprd_partition_t **parts_out, int *count_out);

/* 大小字符串解析: "0x8000" / "512M" / "1G" ... */
uint64_t sprd_string_to_size(const char *s);

/* 改变 diag 模式（踢设备）：自动等待断开并重连（阻塞直至完成或超时） */
int sprd_flash_change_diag_mode(sprd_flash_t *f,
                                sprd_diag_method_t method, sprd_diag_mode_t mode_to,
                                int wait_timeout_ms);

/* ================= EFI/GPT 解析 ================= */
/* 从 user_partition 原始数据解析 GPT（语义同原库 MemoryStream 版：size 为字节数, indices=20） */
int sprd_efi_get_partitions(const uint8_t *data, size_t len,
                            sprd_partition_t **parts_out, int *count_out);
/* 从文件解析 GPT（对应 EfiTableUtils.GetPartitions(filePath)） */
int sprd_efi_get_partitions_from_file(const char *path,
                                      sprd_partition_t **parts_out, int *count_out,
                                      bool *is_emmc_out);

/* 发送并检查响应（VERIFY_ERROR 时自动切换 CRC 重试） */
bool sprd_flash_send_and_check(sprd_flash_t *f, uint16_t send_type, uint16_t expected_type);

#ifdef __cplusplus
}
#endif

#endif /* SPRD_H */
