/* sprd_cli.c - SPRD/Unisoc 设备命令行工具（移植自 ExampleProgram.cs） */
#include "sprd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <pthread.h>
#include <unistd.h>
#include <time.h>
#include <ctype.h>
#include <sys/stat.h>
#include <signal.h>

static sprd_flash_t *g_util;
static sprd_stage_t g_stage, g_sprd_mode;
static sprd_partition_t *g_parts = NULL;
static int g_part_count = 0;
static sprd_get_partitions_method_t g_method = SPRD_GET_PART_CONVERT_EXT_TABLE;
static volatile int g_exit = 0;
static char *g_exec_addr_path = NULL;
static uint32_t g_exec_addr_send = 0;

static pthread_mutex_t log_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_t speed_thread;

static const char *stage_name(sprd_stage_t s)
{
    switch (s) {
    case SPRD_STAGE_BROM: return "BROM";
    case SPRD_STAGE_FDL1: return "FDL1";
    case SPRD_STAGE_FDL2: return "FDL2";
    case SPRD_STAGE_SPRD3: return "SPRD3";
    case SPRD_STAGE_SPRD4: return "SPRD4";
    default: return "?";
    }
}

static void log_cb(const char *msg, void *ud)
{
    (void)ud;
    pthread_mutex_lock(&log_mutex);
    printf("\r%s\n", msg);
    fflush(stdout);
    pthread_mutex_unlock(&log_mutex);
}

static void progress_cb(int pct, void *ud)
{
    (void)ud;
    pthread_mutex_lock(&log_mutex);
    if (pct > 100) pct = 100;
    else if (pct < 0) pct = 0;
    int w = pct * 25 / 100;
    printf("\r[");
    for (int i = 0; i < 25; i++)
        putchar(i < w ? '#' : ' ');
    printf("] %3d%%", pct);
    if (pct == 100)
        printf("\n");
    fflush(stdout);
    pthread_mutex_unlock(&log_mutex);
}

static void *speed_monitor(void *arg)
{
    (void)arg;
    uint64_t last = sprd_flash_get_now_bytes(g_util);
    struct timespec ts = { 0, 500000000L };
    while (!g_exit) {
        nanosleep(&ts, NULL);
        uint64_t now = sprd_flash_get_now_bytes(g_util);
        if (now != last) {
            double speed = (double)(now - last) / 0.5;
            pthread_mutex_lock(&log_mutex);
            printf("\n速度: %.2f MB/s, 已完成: %.2f MB\n",
                   speed / 1024.0 / 1024.0, (double)now / 1024.0 / 1024.0);
            fflush(stdout);
            pthread_mutex_unlock(&log_mutex);
            last = now;
        }
    }
    return NULL;
}

static const char *command_help =
    "指令帮助\n"
    "[]内的参数必填, <>内的参数选填\n"
    "参数指令：\n"
    "--kick：无fdl刷机（将设备踢入sprd4）\n"
    "--kickto [0-127]：将设备踢入指定模式(多数设备1为cali_diag, 2为sprd4)\n"
    "--timeout [毫秒时间]：设置最大超时限制\n"
    "--wait [秒数]：设置等待设备连接的时间(默认30秒)\n"
    "--r：以重连模式连接设备\n"
    "--vid [0xXXXX] / --pid [0xXXXX] / --iface [描述子串] / --serial [序列号]：选择设备\n"
    "（可用环境变量 SPRD_VID/SPRD_PID/SPRD_IFACE/SPRD_SERIAL/SPRD_TIMEOUT/SPRD_WAIT 代替）\n"
    "\n运行时指令：\n"
    "发送并执行fdl：fdl [文件路径] [发送地址（0x格式）]......（支持发送多个文件）\n"
    "利用CVE漏洞跳过验证(仅限brom阶段)：exec_addr [文件路径] [发送地址（0x格式）]\n"
    "写入分区（强制写入在文件路径后加参数force）：w/write_part [分区名] [文件路径] <force>\n"
    "回读分区：r/read_part [分区名] <保存路径> <回读大小> <回读偏移量>\n"
    "备份全机: r/read_part all <保存路径>\n"
    "擦除分区：e/erase_part [分区名]\n"
    "擦除全机（擦除闪存，慎用）：e/erase_part erase_all\n"
    "获取分区大小：ps/part_size [分区名]\n"
    "检查分区是否存在：cp/check_part [分区名]\n"
    "打印(保存)分区表: partition_list/pl <保存分区表路径>\n"
    "重新分区：repartition/rp [分区表文件路径]\n"
    "设置dm-verity：verity [true/false]\n"
    "设置活动槽位：set_active/sa [a/b]\n"
    "关机: off/poweroff\n"
    "开机(至XX模式): rst/reset <fastboot/fb/recovery/rc/factory-reset/fr>\n"
    "\n高级指令：\n"
    "解锁bootloader（仅在特殊fdl2上支持，且需要trustos、sml分区）：unlock_bootloader/ub\n"
    "回锁bootloader（仅在特殊fdl2上支持，且需要trustos、sml分区）：lock_bootloader/lb\n"
    "发送指定数据包：send_packet/sp [0x十六进制字节数据包......(支持多个)]\n"
    "\n参数设置指令:\n"
    "设置块大小：blk_size/bs [大小]\n"
    "设置最大超时限制: timeout [毫秒时间]";

static bool is_command_key(const char *tok)
{
    static const char *keys[] = {
        "fdl", "exec_addr", "r", "read_part", "w", "write_part",
        "e", "erase_part", "ps", "part_size", "cp", "check_part",
        "off", "poweroff", "rst", "reset", "repartition", "rp",
        "partition_list", "pl", "verity", "set_active", "sa",
        "blk_size", "bs", "timeout", "unlock_bootloader", "ub",
        "lock_bootloader", "lb", "send_packet", "sp", "help", NULL
    };
    for (int i = 0; keys[i]; i++)
        if (strcasecmp(tok, keys[i]) == 0)
            return true;
    return false;
}

/* 空格分词，支持引号 */
static char **parse_command(const char *cmd, int *argc_out)
{
    int cap = 16, argc = 0;
    char **argv = malloc(sizeof(char *) * (size_t)cap);
    char *buf = strdup(cmd);
    if (!argv || !buf) {
        free(argv); free(buf);
        return NULL;
    }
    char *p = buf;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (argc >= cap) {
            cap *= 2;
            argv = realloc(argv, sizeof(char *) * (size_t)cap);
        }
        if (*p == '"') {
            p++;
            char *start = p;
            while (*p && *p != '"') p++;
            argv[argc] = strndup(start, (size_t)(p - start));
            if (*p) p++;
        } else {
            char *start = p;
            while (*p && *p != ' ' && *p != '\t') p++;
            argv[argc] = strndup(start, (size_t)(p - start));
        }
        argc++;
    }
    free(buf);
    *argc_out = argc;
    return argv;
}

static void free_argv(char **argv, int argc)
{
    for (int i = 0; i < argc; i++)
        free(argv[i]);
    free(argv);
}

static bool is_dir(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* 单条命令执行，返回 true 表示退出 */
static bool exec_command(char **args, int argc);

static void sigint_handler(int sig)
{
    (void)sig;
    g_exit = 1;
    if (g_util)
        sprd_flash_cancel(g_util);
    else
        _exit(130); /* 连接前中断：直接退出 */
}

int main(int argc, char **argv)
{
    /* 不带 SA_RESTART：让 Ctrl+C 中断 fgets/libusb 等阻塞调用，
     * 否则 glibc signal() 的 BSD 语义会重启系统调用导致必须回车才退出 */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = sigint_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    int wait_time = 30;          /* 秒 */
    int timeout = 5000;
    bool is_reconnected = false;
    bool do_kick = false;
    int kickto = -1;
    sprd_diag_mode_t kick_mode = SPRD_DIAG_DL;
    sprd_transport_config_t cfg = { 0 };
    cfg.timeout_ms = 1000;

    char **cmds = NULL;
    int cmd_count = 0;
    int cap = 16;
    cmds = malloc(sizeof(char *) * (size_t)cap);

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcasecmp(a, "--wait") == 0 && i + 1 < argc) {
            wait_time = atoi(argv[++i]);
        } else if (strcasecmp(a, "--timeout") == 0 && i + 1 < argc) {
            timeout = atoi(argv[++i]);
        } else if (strcasecmp(a, "--kick") == 0) {
            do_kick = true;
            kick_mode = SPRD_DIAG_DL;
        } else if (strcasecmp(a, "--kickto") == 0 && i + 1 < argc) {
            do_kick = true;
            kickto = atoi(argv[++i]);
            if (kickto < 0 || kickto > 127) {
                fprintf(stderr, "kickto 范围 0-127\n");
                return 1;
            }
        } else if (strcasecmp(a, "--r") == 0) {
            is_reconnected = true;
        } else if (strcasecmp(a, "--vid") == 0 && i + 1 < argc) {
            cfg.vid = (uint16_t)sprd_string_to_size(argv[++i]);
        } else if (strcasecmp(a, "--pid") == 0 && i + 1 < argc) {
            cfg.pid = (uint16_t)sprd_string_to_size(argv[++i]);
        } else if (strcasecmp(a, "--iface") == 0 && i + 1 < argc) {
            cfg.iface_desc = argv[++i];
        } else if (strcasecmp(a, "--serial") == 0 && i + 1 < argc) {
            cfg.serial = argv[++i];
        } else if (strcasecmp(a, "-h") == 0 || strcasecmp(a, "--help") == 0) {
            printf("%s\n", command_help);
            return 0;
        } else {
            if (cmd_count >= cap) {
                cap *= 2;
                cmds = realloc(cmds, sizeof(char *) * (size_t)cap);
            }
            cmds[cmd_count++] = argv[i];
        }
    }

    /* 环境变量默认值（命令行参数优先）：
     * SPRD_VID / SPRD_PID / SPRD_IFACE / SPRD_SERIAL / SPRD_TIMEOUT / SPRD_WAIT */
    const char *env;
    if ((env = getenv("SPRD_VID")) && env[0])
        cfg.vid = (uint16_t)sprd_string_to_size(env);
    if ((env = getenv("SPRD_PID")) && env[0])
        cfg.pid = (uint16_t)sprd_string_to_size(env);
    if ((env = getenv("SPRD_IFACE")) && env[0])
        cfg.iface_desc = env;
    if ((env = getenv("SPRD_SERIAL")) && env[0])
        cfg.serial = env;
    if ((env = getenv("SPRD_TIMEOUT")) && env[0])
        timeout = atoi(env);
    if ((env = getenv("SPRD_WAIT")) && env[0])
        wait_time = atoi(env);

    printf("等待设备连接 (dl_diag)...\n");
    sprd_transport_t *transport = NULL;
    sprd_client_t *client = NULL;
    int waited_ms = 0;
    int rc = SPRD_ERR_NO_DEVICE;
    bool connected = false;
    int node_created = sprd_transport_ensure_nodes();
    if (node_created > 0)
        printf("已创建 %d 个 USB 设备节点\n", node_created);
    while (!connected && waited_ms < wait_time * 1000 && !g_exit) {
        /* 设备可能处于 BROM/Android 窗口切换（boot loop），持续重试抓 BROM 窗口 */
        sprd_transport_ensure_nodes(); /* 新枚举的设备节点可能缺失 */
        transport = sprd_transport_open(&cfg);
        if (!transport) {
            usleep(500 * 1000);
            waited_ms += 500;
            continue;
        }
        printf("已连接设备: VID=0x%04x PID=0x%04x Serial=%s\n",
               sprd_transport_vid(transport), sprd_transport_pid(transport),
               sprd_transport_serial(transport) ? sprd_transport_serial(transport) : "-");

        client = sprd_client_new(transport);
        sprd_client_set_timeout(client, timeout);
        g_util = sprd_flash_new(client);
        sprd_flash_set_log_cb(g_util, log_cb, NULL);
        sprd_flash_set_progress_cb(g_util, progress_cb, NULL);
        sprd_flash_set_per_block_size(g_util, 0xFE00);

        if (do_kick) {
            /* 与 C# CLI 一致：--kick/--kickto 都走 CommonMode（firstPacket[8]=0x82），
             * kickto 仅影响 modeTo（决定是否发 autodloader 包） */
            rc = sprd_flash_change_diag_mode(g_util, SPRD_DIAG_COMMON,
                        kickto >= 0 ? (sprd_diag_mode_t)kickto : kick_mode,
                        wait_time * 1000);
            if (rc != SPRD_OK) {
                fprintf(stderr, "踢入 diag 模式失败: %s\n", sprd_strerror(rc));
                return 1;
            }
            printf("已踢入 diag 模式\n");
        }

        rc = sprd_flash_connect(g_util, is_reconnected, &g_sprd_mode, &g_stage);
        if (rc == SPRD_OK) {
            connected = true;
            break;
        }
        fprintf(stderr, "握手失败（%s），设备可能在窗口切换中，继续重试...\n", sprd_strerror(rc));
        sprd_flash_free(g_util);
        g_util = NULL;
        sprd_client_free(client);
        client = NULL;
        sprd_transport_close(transport);
        transport = NULL;
        usleep(500 * 1000);
        waited_ms += 500;
    }
    if (!connected) {
        if (g_exit)
            fprintf(stderr, "已取消\n");
        else
            fprintf(stderr, "等待设备连接超时（%d 秒）\n", wait_time);
        free(cmds);
        return 1;
    }
    printf("SPRD版本: %s\n", stage_name(g_sprd_mode));
    printf("当前阶段: %s\n", stage_name(g_stage));

    if (g_sprd_mode == SPRD_STAGE_SPRD4) {
        while (g_stage < SPRD_STAGE_FDL2) {
            rc = sprd_flash_execute_and_connect(g_util, g_stage, false, NULL);
            if (rc != SPRD_OK) {
                fprintf(stderr, "执行 fdl 失败: %s\n", sprd_strerror(rc));
                return 1;
            }
            g_stage++;
        }
        printf("已进入 FDL2 阶段\n");
    }

    /* 增强：进入 FDL2 后自动获取分区表（原版 CLI 此处为 null 缺陷） */
    if (g_stage >= SPRD_STAGE_FDL2) {
        sprd_partition_t *parts = NULL;
        int count = 0;
        sprd_get_partitions_method_t m = SPRD_GET_PART_CONVERT_EXT_TABLE;
        rc = sprd_flash_get_partitions(g_util, &parts, &count, &m,
                                       SPRD_GET_PART_CONVERT_EXT_TABLE);
        if (rc == SPRD_OK && count > 0) {
            g_parts = parts;
            g_part_count = count;
            g_method = m;
            printf("已获取分区表 (%d 个分区, 方法%d)\n", count, (int)m);
        }
    }

    pthread_create(&speed_thread, NULL, speed_monitor, NULL);

    if (cmd_count > 0) {
        /* 命令行直接执行（按命令关键字拆分） */
        int start = 0;
        for (int i = 0; i <= cmd_count; i++) {
            if (i == cmd_count || is_command_key(cmds[i])) {
                if (i > start) {
                    if (exec_command(cmds + start, i - start))
                        break;
                }
                start = i;
            }
        }
    } else {
        printf("按下 Ctrl+C 以取消读写分区操作\n");
        printf("输入 help 查看指令帮助\n");
        char line[2048];
        while (!g_exit) {
            printf("[%s] ", stage_name(g_stage));
            fflush(stdout);
            if (!fgets(line, sizeof(line), stdin))
                break;
            line[strcspn(line, "\r\n")] = 0;
            if (!line[0])
                continue;
            int ac = 0;
            char **av = parse_command(line, &ac);
            if (av) {
                if (exec_command(av, ac))
                    break;
                free_argv(av, ac);
            }
        }
    }

    g_exit = 1;
    pthread_join(speed_thread, NULL);
    free(g_parts);
    free(g_exec_addr_path);
    free(cmds);
    sprd_flash_free(g_util);
    sprd_client_free(client);
    sprd_transport_close(transport);
    printf("已退出\n");
    return 0;
}

static bool exec_command(char **args, int argc)
{
    if (argc < 1) return false;
    const char *cmd = args[0];

    if (strcasecmp(cmd, "help") == 0) {
        printf("%s\n", command_help);
        return false;
    }

    if (strcasecmp(cmd, "fdl") == 0) {
        if (argc < 3 || access(args[1], R_OK) != 0) {
            printf("%s\n", command_help);
            return false;
        }
        if (g_stage >= SPRD_STAGE_FDL2)
            return false;
        if (g_stage == SPRD_STAGE_BROM)
            sprd_client_set_timeout(sprd_flash_get_client(g_util), 1500);
        for (int i = 1; i + 1 < argc; i += 2) {
            uint32_t addr = (uint32_t)sprd_string_to_size(args[i + 1]);
            int rc = sprd_flash_send_file(g_util, args[i], addr, 528, true);
            if (rc != SPRD_OK) {
                printf("发送 %s 失败: %s\n", args[i], sprd_strerror(rc));
                return false;
            }
        }
        bool able_exec_addr = (g_exec_addr_path != NULL && g_exec_addr_send != 0);
        if (able_exec_addr && g_stage == SPRD_STAGE_BROM) {
            sprd_flash_send_file(g_util, g_exec_addr_path, g_exec_addr_send, 528, false);
        }
        sprd_da_info_t da;
        int rc = sprd_flash_execute_and_connect(g_util, g_stage, able_exec_addr, &da);
        if (rc != SPRD_OK) {
            printf("执行失败: %s\n", sprd_strerror(rc));
            return false;
        }
        g_stage++;
        return false;
    }

    if (strcasecmp(cmd, "exec_addr") == 0) {
        if (argc < 3 || access(args[1], R_OK) != 0) {
            printf("%s\n", command_help);
            return false;
        }
        if (g_stage != SPRD_STAGE_BROM) {
            printf("此命令只能在BROM阶段使用\n");
            return false;
        }
        free(g_exec_addr_path);
        g_exec_addr_path = strdup(args[1]);
        g_exec_addr_send = (uint32_t)sprd_string_to_size(args[2]);
        return false;
    }

    if (strcasecmp(cmd, "r") == 0 || strcasecmp(cmd, "read_part") == 0) {
        if (g_stage < SPRD_STAGE_FDL2)
            return false;
        if (argc < 2) {
            printf("%s\n", command_help);
            return false;
        }
        if (strcasecmp(args[1], "all") == 0 && g_parts) {
            for (int i = 0; i < g_part_count; i++) {
                if (g_exit)
                    break;
                if (strcmp(g_parts[i].name, "userdata") == 0 ||
                    strcmp(g_parts[i].name, "cache") == 0)
                    continue;
                char path[1024];
                if (argc >= 3 && is_dir(args[2]))
                    snprintf(path, sizeof(path), "%s/%s.img", args[2], g_parts[i].name);
                else if (argc >= 3)
                    snprintf(path, sizeof(path), "%s", args[2]);
                else
                    snprintf(path, sizeof(path), "%s.img", g_parts[i].name);
                printf("备份 %s -> %s\n", g_parts[i].name, path);
                uint8_t *pdata = NULL;
                size_t plen = 0;
                int rc = sprd_flash_read_partition_pipeline(g_util, g_parts[i].name,
                                                            g_parts[i].size, 0,
                                                            &pdata, &plen);
                if (rc == SPRD_OK) {
                    FILE *fp = fopen(path, "wb");
                    if (fp) {
                        fwrite(pdata, 1, plen, fp);
                        fclose(fp);
                    }
                    free(pdata);
                }
                if (rc != SPRD_OK) {
                    printf("读取 %s 失败: %s\n", g_parts[i].name, sprd_strerror(rc));
                    if (rc == SPRD_ERR_CANCELLED)
                        break;
                }
            }
            return false;
        }
        if (!sprd_flash_check_partition_exist(g_util, args[1])) {
            printf("分区 %s 不存在\n", args[1]);
            return false;
        }
        char path[1024];
        if (argc >= 3)
            snprintf(path, sizeof(path), "%s", args[2]);
        else
            snprintf(path, sizeof(path), "%s.img", args[1]);
        uint64_t size = (argc >= 4) ? sprd_string_to_size(args[3])
                                    : sprd_flash_get_partition_size(g_util, args[1]);
        uint64_t offset = (argc >= 5) ? sprd_string_to_size(args[4]) : 0;
        uint8_t *pdata = NULL;
        size_t plen = 0;
        int rc = sprd_flash_read_partition_pipeline(g_util, args[1], size, offset,
                                                    &pdata, &plen);
        if (rc == SPRD_OK) {
            FILE *fp = fopen(path, "wb");
            if (fp) {
                fwrite(pdata, 1, plen, fp);
                fclose(fp);
            }
            free(pdata);
        }
        if (rc != SPRD_OK)
            printf("读取 %s 失败: %s\n", args[1], sprd_strerror(rc));
        return false;
    }

    if (strcasecmp(cmd, "w") == 0 || strcasecmp(cmd, "write_part") == 0) {
        if (g_stage < SPRD_STAGE_FDL2)
            return false;
        if (argc < 3 || access(args[2], R_OK) != 0) {
            printf("%s\n", command_help);
            return false;
        }
        FILE *fp = fopen(args[2], "rb");
        if (!fp) {
            printf("无法打开文件 %s\n", args[2]);
            return false;
        }
        fseek(fp, 0, SEEK_END);
        long flen = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        uint8_t *data = malloc((size_t)flen);
        size_t rd = fread(data, 1, (size_t)flen, fp);
        fclose(fp);
        if (rd != (size_t)flen) {
            free(data);
            printf("读取文件失败\n");
            return false;
        }
        int rc;
        bool force = (argc >= 4 && strcasecmp(args[3], "force") == 0);
        if (force && g_method != SPRD_GET_PART_TRAVERSE_COMMON && g_parts) {
            rc = sprd_flash_write_partition_without_verify_pipeline(g_util, args[1],
                                                                    g_parts, g_part_count,
                                                                    data, (size_t)flen);
        } else {
            rc = sprd_flash_write_partition_pipeline(g_util, args[1], data, (size_t)flen);
        }
        free(data);
        if (rc != SPRD_OK)
            printf("写入 %s 失败: %s\n", args[1], sprd_strerror(rc));
        return false;
    }

    if (strcasecmp(cmd, "e") == 0 || strcasecmp(cmd, "erase_part") == 0) {
        if (g_stage < SPRD_STAGE_FDL2)
            return false;
        if (argc < 2) {
            printf("%s\n", command_help);
            return false;
        }
        int rc = sprd_flash_erase_partition(g_util, args[1], 40000);
        if (rc != SPRD_OK)
            printf("擦除 %s 失败: %s\n", args[1], sprd_strerror(rc));
        return false;
    }

    if (strcasecmp(cmd, "ps") == 0 || strcasecmp(cmd, "part_size") == 0) {
        if (g_stage < SPRD_STAGE_FDL2)
            return false;
        if (argc < 2) {
            printf("%s\n", command_help);
            return false;
        }
        if (sprd_flash_check_partition_exist(g_util, args[1])) {
            uint64_t sz = sprd_flash_get_partition_size(g_util, args[1]);
            printf("%lluMB\n", (unsigned long long)(sz / 1024 / 1024));
        } else {
            printf("分区 %s 不存在\n", args[1]);
        }
        return false;
    }

    if (strcasecmp(cmd, "cp") == 0 || strcasecmp(cmd, "check_part") == 0) {
        if (argc < 2)
            return false;
        bool exists = sprd_flash_check_partition_exist(g_util, args[1]);
        printf("%s: %s\n", args[1], exists ? "存在" : "不存在");
        return false;
    }

    if (strcasecmp(cmd, "off") == 0 || strcasecmp(cmd, "poweroff") == 0) {
        sprd_flash_shutdown(g_util);
        return true;
    }

    if (strcasecmp(cmd, "rst") == 0 || strcasecmp(cmd, "reset") == 0) {
        if (argc >= 2) {
            sprd_reset_mode_t m;
            if (strcasecmp(args[1], "fastboot") == 0 || strcasecmp(args[1], "fb") == 0)
                m = SPRD_RESET_FASTBOOT;
            else if (strcasecmp(args[1], "recovery") == 0 || strcasecmp(args[1], "rc") == 0 ||
                     strcasecmp(args[1], "rec") == 0)
                m = SPRD_RESET_RECOVERY;
            else if (strcasecmp(args[1], "factory-reset") == 0 || strcasecmp(args[1], "fr") == 0)
                m = SPRD_RESET_FACTORY;
            else {
                printf("未知的重置模式\n");
                return false;
            }
            sprd_flash_reset_to_custom_mode(g_util, m);
        }
        sprd_flash_power_on(g_util);
        return true;
    }

    if (strcasecmp(cmd, "repartition") == 0 || strcasecmp(cmd, "rp") == 0) {
        if (g_stage < SPRD_STAGE_FDL2)
            return false;
        if (argc < 2 || access(args[1], R_OK) != 0) {
            printf("%s\n", command_help);
            return false;
        }
        sprd_partition_t *parts = NULL;
        int count = 0;
        int rc = sprd_partitions_load_xml(args[1], &parts, &count);
        if (rc != SPRD_OK) {
            printf("解析分区表失败: %s\n", sprd_strerror(rc));
            return false;
        }
        rc = sprd_flash_repartition(g_util, parts, count);
        if (rc != SPRD_OK)
            printf("重新分区失败: %s\n", sprd_strerror(rc));
        else {
            free(g_parts);
            g_parts = parts;
            g_part_count = count;
            printf("重新分区完成\n");
            return false;
        }
        free(parts);
        return false;
    }

    if (strcasecmp(cmd, "partition_list") == 0 || strcasecmp(cmd, "pl") == 0) {
        if (g_stage < SPRD_STAGE_FDL2 || !g_parts)
            return false;
        for (int i = 0; i < g_part_count; i++) {
            /* 与 C# Partition.ToString() 一致：Math.Round(size / 2^indices) */
            int shift = g_parts[i].indices_to_mb;
            uint64_t half = shift > 0 ? (1ULL << (shift - 1)) : 0;
            uint64_t mb = (g_parts[i].size + half) >> shift;
            printf("name : %s , size : %llu\n", g_parts[i].name,
                   (unsigned long long)mb);
        }
        if (argc >= 2) {
            int rc = sprd_partitions_save_xml(g_parts, g_part_count, args[1]);
            if (rc == SPRD_OK)
                printf("已保存分区表到 %s\n", args[1]);
            else
                printf("保存分区表失败\n");
        }
        return false;
    }

    if (strcasecmp(cmd, "verity") == 0) {
        if (g_stage < SPRD_STAGE_FDL2)
            return false;
        if (argc < 2) {
            printf("%s\n", command_help);
            return false;
        }
        if (!g_parts || g_method == SPRD_GET_PART_TRAVERSE_COMMON) {
            printf("当前fdl不支持此功能\n");
            return false;
        }
        bool enable = (strcasecmp(args[1], "true") == 0);
        int rc = sprd_flash_set_dm_verity(g_util, enable, g_parts, g_part_count);
        if (rc != SPRD_OK)
            printf("设置 dm-verity 失败: %s\n", sprd_strerror(rc));
        return false;
    }

    if (strcasecmp(cmd, "set_active") == 0 || strcasecmp(cmd, "sa") == 0) {
        if (g_stage < SPRD_STAGE_FDL2)
            return false;
        if (argc < 2) {
            printf("%s\n", command_help);
            return false;
        }
        sprd_slot_t slot;
        if (strcasecmp(args[1], "a") == 0)
            slot = SPRD_SLOT_A;
        else if (strcasecmp(args[1], "b") == 0)
            slot = SPRD_SLOT_B;
        else {
            printf("未知的槽位\n");
            return false;
        }
        int rc = sprd_flash_set_active_slot(g_util, slot);
        if (rc != SPRD_OK)
            printf("设置活动槽位失败: %s\n", sprd_strerror(rc));
        return false;
    }

    if (strcasecmp(cmd, "blk_size") == 0 || strcasecmp(cmd, "bs") == 0) {
        if (argc < 2) {
            printf("%s\n", command_help);
            return false;
        }
        uint16_t sz = (uint16_t)sprd_string_to_size(args[1]);
        sprd_flash_set_per_block_size(g_util, sz);
        printf("已设置块大小为 %uB\n", sz);
        return false;
    }

    if (strcasecmp(cmd, "timeout") == 0) {
        if (argc < 2) {
            printf("%s\n", command_help);
            return false;
        }
        int ms = atoi(args[1]);
        sprd_client_set_timeout(sprd_flash_get_client(g_util), ms);
        printf("已设置超时为 %d 毫秒\n", ms);
        return false;
    }

    if (strcasecmp(cmd, "unlock_bootloader") == 0 || strcasecmp(cmd, "ub") == 0) {
        int rc = sprd_flash_set_bootloader_lock(g_util, false);
        printf("%s\n", rc == SPRD_OK ? "解锁bootloader成功" : "当前fdl不支持解锁bootloader");
        return false;
    }

    if (strcasecmp(cmd, "lock_bootloader") == 0 || strcasecmp(cmd, "lb") == 0) {
        int rc = sprd_flash_set_bootloader_lock(g_util, true);
        printf("%s\n", rc == SPRD_OK ? "回锁bootloader成功" : "当前fdl不支持回锁bootloader");
        return false;
    }

    if (strcasecmp(cmd, "send_packet") == 0 || strcasecmp(cmd, "sp") == 0) {
        if (argc >= 2) {
            for (int i = 1; i < argc; i++) {
                uint16_t t = (uint16_t)sprd_string_to_size(args[i]);
                sprd_packet_t p;
                int rc = sprd_client_send_and_receive(sprd_flash_get_client(g_util),
                                                      t, NULL, 0, &p);
                if (rc == SPRD_OK) {
                    printf("发送 0x%04X，接收 0x%04X (len=%zu)\n", t, p.type, p.len);
                    sprd_packet_free(&p);
                } else {
                    printf("发送 0x%04X 失败: %s\n", t, sprd_strerror(rc));
                }
            }
        }
        return false;
    }

    printf("%s\n", command_help);
    return false;
}
