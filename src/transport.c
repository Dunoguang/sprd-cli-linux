/* transport.c - libusb 传输层（替代原 C# 版的 System.IO.Ports/Windows COM 口） */
#include "sprd.h"
#include <libusb-1.0/libusb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <stdarg.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

#define SPRD_DEFAULT_VID 0x1782 /* Spreadtrum / Unisoc */

static char g_last_error[256] = "未知错误";

struct sprd_transport {
    libusb_context *ctx;
    libusb_device_handle *dev;
    uint8_t iface_num;
    uint8_t ep_in;
    uint8_t ep_out;
    int timeout_ms;
    char last_error[256];

    uint16_t vid, pid;
    char *iface_desc;
    char *serial;
};

static void set_error(sprd_transport_t *t, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

static void set_error(sprd_transport_t *t, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t->last_error, sizeof(t->last_error), fmt, ap);
    va_end(ap);
}

static int has_bulk_endpoints(const struct libusb_interface_descriptor *alt,
                              uint8_t *ep_in, uint8_t *ep_out)
{
    uint8_t in = 0, out = 0;
    for (int e = 0; e < alt->bNumEndpoints; e++) {
        const struct libusb_endpoint_descriptor *ep = &alt->endpoint[e];
        if ((ep->bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) != LIBUSB_TRANSFER_TYPE_BULK)
            continue;
        if (ep->bEndpointAddress & LIBUSB_ENDPOINT_IN)
            in = ep->bEndpointAddress;
        else
            out = ep->bEndpointAddress;
    }
    if (in && out) {
        *ep_in = in;
        *ep_out = out;
        return 1;
    }
    return 0;
}

/* 接口匹配（num_ifaces = 设备接口总数）：
 * 1. CDC ACM 类
 * 2. 描述含 DIAG/U2S/SPRD（或用户指定子串）
 * 3. 单接口设备：有 bulk 端点即接受（U2S DIAG 是 vendor specific 且无描述） */
static int iface_matches(libusb_device_handle *dev,
                         const struct libusb_interface_descriptor *alt,
                         const char *iface_desc, int num_ifaces,
                         uint8_t *ep_in, uint8_t *ep_out)
{
    char desc[128] = {0};
    int is_cdc_acm = (alt->bInterfaceClass == 0x02 && alt->bInterfaceSubClass == 0x02);

    if (alt->iInterface != 0)
        libusb_get_string_descriptor_ascii(dev, alt->iInterface,
                                           (unsigned char *)desc, sizeof(desc));

    int desc_match = 0;
    if (iface_desc && iface_desc[0])
        desc_match = (strcasestr(desc, iface_desc) != NULL);
    else
        desc_match = (strcasestr(desc, "DIAG") || strcasestr(desc, "U2S") ||
                      strcasestr(desc, "SPRD"));

    if (!has_bulk_endpoints(alt, ep_in, ep_out))
        return 0;
    if (is_cdc_acm || desc_match)
        return 1;
    /* U2S DIAG：vendor specific + 无描述 + 单接口 → 直接接受 */
    if (num_ifaces == 1)
        return 1;
    return 0;
}

static int try_open_device(libusb_device *dev,
                           const sprd_transport_config_t *cfg,
                           libusb_device_handle **out_handle,
                           uint8_t *out_iface, uint8_t *out_ep_in, uint8_t *out_ep_out)
{
    struct libusb_device_descriptor dd;
    libusb_get_device_descriptor(dev, &dd);

    uint16_t want_vid = cfg->vid ? cfg->vid : SPRD_DEFAULT_VID;
    if (dd.idVendor != want_vid)
        return 0;
    if (cfg->pid && dd.idProduct != cfg->pid)
        return 0;

    /* 序列号匹配（需要打开设备读字符串） */
    if (cfg->serial && cfg->serial[0]) {
        libusb_device_handle *probe = NULL;
        if (libusb_open(dev, &probe) != LIBUSB_SUCCESS)
            return 0;
        unsigned char sernum[64] = {0};
        if (dd.iSerialNumber)
            libusb_get_string_descriptor_ascii(probe, dd.iSerialNumber, sernum, sizeof(sernum));
        libusb_close(probe);
        if (strcmp((char *)sernum, cfg->serial) != 0)
            return 0;
    }

    libusb_device_handle *handle = NULL;
    if (libusb_open(dev, &handle) != LIBUSB_SUCCESS)
        return 0;

    libusb_set_auto_detach_kernel_driver(handle, 1);

    struct libusb_config_descriptor *cfgdesc = NULL;
    int found = 0;
    if (libusb_get_active_config_descriptor(dev, &cfgdesc) == LIBUSB_SUCCESS) {
        for (int i = 0; i < cfgdesc->bNumInterfaces && !found; i++) {
            const struct libusb_interface *iface = &cfgdesc->interface[i];
            for (int a = 0; a < iface->num_altsetting && !found; a++) {
                const struct libusb_interface_descriptor *alt = &iface->altsetting[a];
                uint8_t ep_in, ep_out;
                if (iface_matches(handle, alt, cfg->iface_desc,
                                  cfgdesc->bNumInterfaces, &ep_in, &ep_out)) {
                    if (libusb_claim_interface(handle, alt->bInterfaceNumber) == LIBUSB_SUCCESS) {
                        *out_handle = handle;
                        *out_iface = alt->bInterfaceNumber;
                        *out_ep_in = ep_in;
                        *out_ep_out = ep_out;
                        found = 1;
                    }
                }
            }
        }
        libusb_free_config_descriptor(cfgdesc);
    }

    if (!found) {
        libusb_close(handle);
        return 0;
    }
    return 1;
}

/* U2S 激活：SET_CONTROL_LINE_STATE wValue=0x601
 * （spd_dump 同款 —— SPRD BROM 依赖此请求的私有位激活 bulk 通信，
 *   标准 0x03 DTR/RTS 会被忽略导致端点 STALL） */
static void cdc_acm_init(sprd_transport_t *t)
{
    int rc = libusb_control_transfer(t->dev, 0x21, 0x22 /* SET_CONTROL_LINE_STATE */,
                                     0x601, t->iface_num, NULL, 0, 1000);
    if (rc < 0)
        set_error(t, "U2S 激活请求失败: %s", libusb_error_name(rc));
}

static int find_and_open(sprd_transport_t *t, const sprd_transport_config_t *cfg)
{
    libusb_device **list = NULL;
    ssize_t cnt = libusb_get_device_list(t->ctx, &list);
    if (cnt < 0) {
        set_error(t, "libusb_get_device_list 失败: %s", libusb_error_name((int)cnt));
        return SPRD_ERR_IO;
    }
    int rc = SPRD_ERR_NO_DEVICE;
    for (ssize_t i = 0; i < cnt; i++) {
        libusb_device_handle *handle = NULL;
        uint8_t iface, ep_in, ep_out;
        if (try_open_device(list[i], cfg, &handle, &iface, &ep_in, &ep_out)) {
            t->dev = handle;
            t->iface_num = iface;
            t->ep_in = ep_in;
            t->ep_out = ep_out;
            struct libusb_device_descriptor dd;
            libusb_get_device_descriptor(list[i], &dd);
            t->vid = dd.idVendor;
            t->pid = dd.idProduct;
            if (dd.iSerialNumber) {
                unsigned char sernum[64] = {0};
                libusb_get_string_descriptor_ascii(handle, dd.iSerialNumber, sernum, sizeof(sernum));
                free(t->serial);
                t->serial = strdup((char *)sernum);
            }
            cdc_acm_init(t);
            rc = SPRD_OK;
            break;
        }
    }
    libusb_free_device_list(list, 1);
    if (rc != SPRD_OK)
        set_error(t, "未找到 SPRD 设备 (vid=0x%04x pid=%s%s%s)",
                  cfg->vid ? cfg->vid : SPRD_DEFAULT_VID,
                  cfg->pid ? "0x" : "任意", cfg->pid ? "0000" : "",
                  cfg->pid ? "" : "");
    return rc;
}

/* 设备是否存在于总线上 */
static int device_present(sprd_transport_t *t)
{
    libusb_device **list = NULL;
    ssize_t cnt = libusb_get_device_list(t->ctx, &list);
    if (cnt < 0)
        return 0;
    int present = 0;
    for (ssize_t i = 0; i < cnt; i++) {
        struct libusb_device_descriptor dd;
        libusb_get_device_descriptor(list[i], &dd);
        if (dd.idVendor == t->vid && (t->pid == 0 || dd.idProduct == t->pid)) {
            present = 1;
            break;
        }
    }
    libusb_free_device_list(list, 1);
    return present;
}

sprd_transport_t *sprd_transport_open(const sprd_transport_config_t *cfg)
{
    static libusb_context *global_ctx = NULL;
    if (!global_ctx && libusb_init(&global_ctx) != LIBUSB_SUCCESS) {
        snprintf(g_last_error, sizeof(g_last_error), "libusb_init 失败");
        return NULL;
    }

    sprd_transport_t *t = calloc(1, sizeof(*t));
    if (!t) {
        snprintf(g_last_error, sizeof(g_last_error), "内存不足");
        return NULL;
    }
    t->ctx = global_ctx;
    t->timeout_ms = (cfg && cfg->timeout_ms) ? cfg->timeout_ms : 1000;
    t->vid = 0;
    t->pid = 0;

    sprd_transport_config_t local = {0};
    if (cfg) {
        local = *cfg;
        if (cfg->iface_desc)
            t->iface_desc = strdup(cfg->iface_desc);
        if (cfg->serial)
            t->serial = strdup(cfg->serial);
    }

    if (find_and_open(t, &local) != SPRD_OK) {
        snprintf(g_last_error, sizeof(g_last_error), "%s", t->last_error[0] ? t->last_error : "未找到设备");
        sprd_transport_close(t);
        return NULL;
    }
    return t;
}

void sprd_transport_close(sprd_transport_t *t)
{
    if (!t)
        return;
    if (t->dev) {
        libusb_release_interface(t->dev, t->iface_num);
        libusb_close(t->dev);
        t->dev = NULL;
    }
    free(t->iface_desc);
    free(t->serial);
    free(t);
}

int sprd_transport_write(sprd_transport_t *t, const uint8_t *data, size_t len)
{
    int transferred = 0;
    int rc = libusb_bulk_transfer(t->dev, t->ep_out, (unsigned char *)data,
                                  (int)len, &transferred, t->timeout_ms);
    if (rc == LIBUSB_ERROR_TIMEOUT)
        return SPRD_ERR_TIMEOUT;
    if (rc != LIBUSB_SUCCESS) {
        set_error(t, "bulk 写失败: %s", libusb_error_name(rc));
        return SPRD_ERR_IO;
    }
    return transferred;
}

int sprd_transport_read(sprd_transport_t *t, uint8_t *buf, size_t maxlen)
{
    int transferred = 0;
    int rc = libusb_bulk_transfer(t->dev, t->ep_in, buf, (int)maxlen,
                                  &transferred, t->timeout_ms);
    if (rc == LIBUSB_ERROR_TIMEOUT)
        return 0; /* 与 SerialPort.Read 超时返回 0 一致 */
    if (rc != LIBUSB_SUCCESS) {
        set_error(t, "bulk 读失败: %s", libusb_error_name(rc));
        return SPRD_ERR_IO;
    }
    return transferred;
}

int sprd_transport_wait_gone(sprd_transport_t *t, int timeout_ms)
{
    int waited = 0;
    /* 关闭当前句柄（设备可能已被拔出） */
    if (t->dev) {
        libusb_release_interface(t->dev, t->iface_num);
        libusb_close(t->dev);
        t->dev = NULL;
    }
    while (device_present(t)) {
        usleep(100 * 1000);
        waited += 100;
        if (timeout_ms > 0 && waited >= timeout_ms)
            return SPRD_ERR_TIMEOUT;
    }
    return SPRD_OK;
}

int sprd_transport_reopen(sprd_transport_t *t, int timeout_ms)
{
    int waited = 0;
    sprd_transport_config_t cfg = {0};
    cfg.vid = t->vid;
    cfg.pid = 0; /* diag 模式切换后 PID 可能变化，只按 VID+接口匹配 */
    cfg.iface_desc = t->iface_desc;
    cfg.timeout_ms = t->timeout_ms;

    while (1) {
        int rc = find_and_open(t, &cfg);
        if (rc == SPRD_OK)
            return SPRD_OK;
        usleep(200 * 1000);
        waited += 200;
        if (timeout_ms > 0 && waited >= timeout_ms)
            return SPRD_ERR_TIMEOUT;
    }
}

void sprd_transport_set_timeout(sprd_transport_t *t, int ms)
{
    t->timeout_ms = ms;
}

int sprd_transport_get_timeout(const sprd_transport_t *t)
{
    return t->timeout_ms;
}

const char *sprd_transport_last_error(const sprd_transport_t *t)
{
    if (t)
        return t->last_error;
    return g_last_error;
}

uint16_t sprd_transport_vid(const sprd_transport_t *t) { return t->vid; }
uint16_t sprd_transport_pid(const sprd_transport_t *t) { return t->pid; }
const char *sprd_transport_serial(const sprd_transport_t *t) { return t->serial; }

/* ================= USB 节点保障（Android chroot 环境） =================
 * Android 手机 chroot 下 /dev/bus/usb 节点常缺失（无 udev 自动创建），
 * libusb 无法打开设备。此函数遍历 sysfs，为每个 USB 设备创建/修复节点。
 * 对应原 sfd-up 脚本的枚举建节点逻辑（mknod c 189, minor=(bus-1)*128+dev-1）。 */
int sprd_transport_ensure_nodes(void)
{
    int created = 0;
    DIR *d = opendir("/sys/bus/usb/devices");
    if (!d)
        return created; /* sysfs 不可用则跳过（节点可能已存在） */

    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char base[512];
        snprintf(base, sizeof(base), "/sys/bus/usb/devices/%s", e->d_name);

        char p[600];
        snprintf(p, sizeof(p), "%s/busnum", base);
        FILE *bf = fopen(p, "r");
        if (!bf)
            continue;
        snprintf(p, sizeof(p), "%s/devnum", base);
        FILE *df = fopen(p, "r");
        if (!df) {
            fclose(bf);
            continue;
        }
        int bus = 0, dev = 0;
        if (fscanf(bf, "%d", &bus) != 1 || fscanf(df, "%d", &dev) != 1 ||
            bus <= 0 || dev <= 0) {
            fclose(bf);
            fclose(df);
            continue;
        }
        fclose(bf);
        fclose(df);

        char dir[128], node[256];
        snprintf(dir, sizeof(dir), "/dev/bus/usb/%03d", bus);
        mkdir(dir, 0755);
        snprintf(node, sizeof(node), "%s/%03d", dir, dev);

        struct stat st;
        if (stat(node, &st) != 0) {
            /* 节点缺失：mknod 创建 usbfs 字符设备 */
            if (mknod(node, S_IFCHR | 0666,
                      makedev(189, (bus - 1) * 128 + (dev - 1))) == 0) {
                chmod(node, 0666);
                created++;
            }
        } else if (!S_ISCHR(st.st_mode) || (st.st_mode & 0777) != 0666) {
            chmod(node, 0666);
        }
    }
    closedir(d);

    /* 顺带把已有节点权限统一为 666（同 sfd-up 行为） */
    DIR *bd = opendir("/dev/bus/usb");
    if (bd) {
        struct dirent *be;
        while ((be = readdir(bd))) {
            if (be->d_name[0] == '.')
                continue;
            char bdir[512];
            snprintf(bdir, sizeof(bdir), "/dev/bus/usb/%s", be->d_name);
            DIR *dd = opendir(bdir);
            if (!dd)
                continue;
            struct dirent *de;
            while ((de = readdir(dd))) {
                if (de->d_name[0] == '.')
                    continue;
                char node[1024];
                snprintf(node, sizeof(node), "%s/%s", bdir, de->d_name);
                chmod(node, 0666);
            }
            closedir(dd);
        }
        closedir(bd);
    }
    return created;
}
