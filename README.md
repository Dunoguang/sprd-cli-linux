# sprd-cli-linux (SPRDClientCoreForLinux)

> Unisoc(Spreadtrum) 设备的 Linux C 客户端库（libusb 传输层），
> 用于 Brom/Fdl1/Fdl2 阶段的刷机、分区读写、diag 模式切换等。

## 原作者声明

本项目是 [SPRDClientCore](https://github.com/YC-nw/SPRDClientCore)（C# / Windows COM 口）的 **Linux C / libusb 移植版**。

- 原项目作者：**YC-nw**（[github.com/YC-nw/SPRDClientCore](https://github.com/YC-nw/SPRDClientCore)）
- 协议逻辑、命令集、算法（校验和/HDLC/GPT 解析）均移植自原项目
- 本移植版仅替换传输层（Windows 串口 → Linux libusb）并提供 CLI 工具
- 许可证：GPL-3.0，与上游一致（见 LICENSE）

## 特性

- **Brom/Fdl1/Fdl2 全阶段**：握手识别（sprd3/sprd4）、发送 fdl 到指定地址并执行
- **分区操作**：读写分区、擦除、分区表获取（GPT / READ_PARTITION / 常见分区遍历）、重新分区
- **NV 特殊处理**：fixnv1 写回时自动重算 CRC16NV、runtimenv 自动擦除、calinv 跳过
- **免校验写**：skip_verify 临时改名机制（写 vbmeta 等校验分区）
- **diag 模式切换**：踢设备到 cali_diag / dl_diag（含 autodloader 流程，自动等待 USB 重枚举）
- **bootloader 操作**：解锁/回锁、设置活动槽位、dm-verity、恢复/快速启动/恢复出厂

## 依赖

- libusb-1.0（`pacman -S libusb` / `apt install libusb-1.0-0-dev`）
- gcc / make
- python3（仅运行交叉验证测试）

## 构建

```sh
make            # 生成 libsprd.a 与 sprd_cli
make test       # 交叉验证测试（1400+ 向量，与 Python 独立实现比对）
make clean
```

## 使用

### CLI 工具

```sh
# 等待设备并以默认 VID 0x1782 连接（需 root 或配置 udev 规则）
sudo ./sprd_cli

# 指定设备 + 踢入 dl_diag
sudo ./sprd_cli --vid 0x1782 --pid 0x4d00 --kick

# 指定接口描述子串（设备处于 Android 模式时有多个接口）
sudo ./sprd_cli --iface "SPRD U2S DIAG"

# 命令行直接执行命令
sudo ./sprd_cli r boot boot.img
sudo ./sprd_cli w boot boot.img force
sudo ./sprd_cli r all /backup/dir
```

运行时指令（stdin 交互）：

```
fdl [文件] [地址0x格式] [...]        发送并执行 fdl
exec_addr [文件] [地址]              BROM 阶段 exec 地址（CVE 跳过验证）
w/write_part [分区] [文件] <force>   写入分区
r/read_part [分区|all] [路径] [大小] [偏移]   回读分区 / 备份全机
e/erase_part [分区|erase_all]       擦除分区 / 全机（慎用）
ps/part_size [分区]                  分区大小
cp/check_part [分区]                分区存在性
pl/partition_list [路径]            打印/保存分区表
rp/repartition [xml]                重新分区
verity [true/false]                 dm-verity
sa/set_active [a/b]                 活动槽位
off/poweroff                        关机
rst/reset <fb|rc|fr>                重启至 fastboot/recovery/恢复出厂
ub/lb                               解锁/回锁 bootloader
sp/send_packet [0x命令...]          发送原始命令
bs/blk_size [大小]                  设置块大小
timeout [毫秒]                      设置超时
```

### C 库

```c
#include <sprd.h>

/* 1. 打开传输层（libusb） */
sprd_transport_config_t cfg = { .vid = 0x1782, .timeout_ms = 1000 };
sprd_transport_t *t = sprd_transport_open(&cfg);

/* 2. 协议处理器 */
sprd_client_t *c = sprd_client_new(t);
sprd_client_set_log_cb(c, my_log, NULL);

/* 3. Flash 工具 */
sprd_flash_t *f = sprd_flash_new(c);
sprd_flash_set_progress_cb(f, my_progress, NULL);

sprd_stage_t sprd_mode, stage;
sprd_flash_connect(f, false, &sprd_mode, &stage);   /* 握手 */

uint8_t *data; size_t len;
sprd_flash_read_partition(f, "boot", 0, 0, &data, &len);  /* 读分区 */
sprd_flash_write_partition(f, "boot", data, len);         /* 写分区 */
```

模块划分（对应原 C# 文件）：

| C 文件 | 对应原文件 | 说明 |
|---|---|---|
| `src/checksum.c` | `CheckSums.cs` | SprdChecksum / CRC16(0x1021) / CRC16NV 查表 |
| `src/hdlc.c` | `HdlcEncoder.cs` | HDLC 帧编码（0x7E 边界 / 0x7D 转义） |
| `src/transport.c` | `SprdProtocolHandler.cs`(端口部分) | libusb 传输：设备发现/CDC ACM/重枚举 |
| `src/protocol.c` | `SprdProtocolHandler.cs`(协议部分) | 帧状态机、校验切换、重试、LOG 包跳过 |
| `src/flash_utils.c` | `SprdFlashUtils.cs` | 握手/读写分区/分区表/重分区/diag 切换 |
| `src/efi_table.c` | `EfiTableUtils.cs` | GPT 分区表解析 |
| `examples/sprd_cli.c` | `ExampleProgram.cs` | 命令行工具 |

## 设备与 udev

默认 VID `0x1782`（Spreadtrum/Unisoc）。设备在 BROM/diag 模式重新枚举后 PID 可能变化，
因此 PID 未指定时按 VID + DIAG 接口自动匹配（CDC ACM 或接口描述含 DIAG/U2S）。

udev 规则示例（非 root 使用）：

```
SUBSYSTEM=="usb", ATTR{idVendor}=="1782", MODE="0666"
```

## 与 C# 原版的差异

1. **传输层**：Windows COM 口 → Linux libusb（CDC ACM bulk 端点，自动 SET_LINE_CODING/SET_CONTROL_LINE_STATE）
2. **端口发现**：WMI 查询 "SPRD U2S DIAG" → libusb 枚举（VID/PID/接口描述/序列号过滤）
3. **ChangeDiagnosticMode**：等待断开/重连由 `sprd_transport_wait_gone/reopen` 轮询实现
4. **CLI 增强**：进入 FDL2 后自动获取分区表（原版 `PartitionList` 为 null，pl/verity/force 不可用）
5. **帧接收**：流式状态机（原版依赖"一次读入整帧"，跨块/粘连帧更稳健）

## 与 C# 原版的行为对齐细节

- `--kick`/`--kickto` 均走 CommonMode（firstPacket[8]=0x82），kickto 仅决定是否追加
  autodloader 包（与原版 CLI 一致；CustomOneTimeMode 仅库 API 可用）
- 流水线读写窗口 = 20（对齐原版 Channel 容量）
- 读流水线 `READ_START` 用 `size + offset`（64 位，对齐 async 版）；同步版保持 32 位截断
- 分区表 XML 加载时 size(MB) 换算为字节（原版此处为缺陷：加载后 Size 语义为 MB，
  会导致 rp 后 read all 读取大小错误）

## 已知限制

- 转码模式（BROM 握手阶段）的数据/校验和不得含 `0x7E`/`0x7D`（原库同款行为，握手小包不受影响）；
  FDL2 阶段已 `DISABLE_TRANSCODE`，大数据传输走非转码路径
- 流水线极速读写（对应 C# `WritePartitionAsync`/`ReadPartitionCustomizeAsync`）：窗口 20 预发，
  读写分区走流水线路径（`sprd_flash_read_partition_pipeline` / `sprd_flash_write_partition_pipeline`）
- `sprd_flash_get_partition_size` 的 NAND 探测为阻塞式二分，耗时较长

## License

与上游一致（见 LICENSE）。
