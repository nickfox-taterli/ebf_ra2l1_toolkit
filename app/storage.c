#include "storage.h"
#include "lab.h"
#include "buses.h"
#include "can.h"
#include "rs485.h"
#include "wifi.h"
#include "protocol.h"
#include <string.h>

#define MAGIC 0x31474643u
enum { KEEP_CAN = 1, KEEP_485 = 2, KEEP_TTL = 4, KEEP_LED = 8 };

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint8_t mask;
    uint8_t lights;
    uint8_t kind[3];
    uint8_t reserved[3];
    can_config_t can;
    uint8_t ports[3][12];
    /* 沿用 CFG1 的空白区, 老配置这几个字节全为 0. */
    uint32_t boots;
    uint32_t minutes;
    uint8_t spare[48];
    uint32_t crc;
} profile_t;

_Static_assert(sizeof(profile_t) == 128, "EEPROM half");
static uint8_t boot_status;
static uint32_t boots;
static uint32_t minutes;

uint32_t profile_boots(void)
{
    return boots;
}

uint32_t profile_minutes(void)
{
    return minutes;
}

static int latest(profile_t *v)
{
    profile_t tmp;
    int best = -1;
    for (int i = 0; i < 2; i++) {
        if (!eeprom_half(i, (uint8_t *)&tmp, false)) {
            return -2;
        }
        if (tmp.magic == MAGIC && tmp.crc == protocol_crc32((uint8_t *)&tmp, 124) &&
            (best < 0 || (int32_t)(tmp.version - v->version) > 0)) {
            best = i;
            *v = tmp;
        }
    }
    return best;
}

static void snapshot(profile_t *v, unsigned mask)
{
    uint8_t buf[sizeof(can_profile_t)];
    unsigned n = 0;
    v->mask = mask;
    if ((mask & KEEP_CAN) && can_buffer_bytes()) {
        can_command(CAN_CONFIG, NULL, 0, buf, &n);
        memcpy(&v->can, buf, sizeof(v->can));
    }
    n = 0;
    lab_command(LAB_BOARD, NULL, 0, buf, &n);
    v->lights = mask & KEEP_LED ? buf[0] : 0;
    n = 0;
    rs485_command(SERIAL_LIST, NULL, 0, buf, &n);
    for (unsigned i = 0; i < 3; i++) {
        uint8_t *p = buf + i * 65;
        if (!p[0] || !(mask & (p[0] == 1 ? KEEP_TTL : KEEP_485))) {
            continue;
        }
        v->kind[i] = p[0];
        memcpy(v->ports[i], p + 1, 12);
        /* 手动加载只恢复串口格式和接线, 不开从站, 不回显, 不重发任务. */
        v->ports[i][7] = 0;
        v->ports[i][10] &= 6;
    }
}

static uint8_t restore(const profile_t *v)
{
    uint8_t live[195];
    unsigned n = 0;
    rs485_command(SERIAL_LIST, NULL, 0, live, &n);
    if (v->can.mode && can_buffer_bytes()) {
        return BUSY;
    }
    for (unsigned i = 0; i < 3; i++) {
        if (v->kind[i] && live[i * 65]) {
            return BUSY;
        }
    }
    uint8_t err = OK;
    if (v->can.mode) {
        err = can_command(CAN_OPEN, (const uint8_t *)&v->can, sizeof(v->can), NULL, &n);
        if (err) {
            return err;
        }
    }
    unsigned i;
    for (i = 0; i < 3; i++) {
        if (v->kind[i]) {
            unsigned cmd = v->kind[i] == 1 ? TTL_OPEN : RS_OPEN;
            err = rs485_command(cmd, v->ports[i], 12, NULL, &n);
            if (err) {
                break;
            }
        }
    }
    if (!err) {
        if (v->mask & KEEP_LED) {
            lab_lights(7, v->lights);
        }
        return OK;
    }
    /* 一个端口启动失败, 只撤销本次新打开的通道. */
    if (v->can.mode) {
        can_command(CAN_CLOSE, NULL, 0, NULL, &n);
    }
    while (i) {
        --i;
        if (v->kind[i] == 1) {
            uint8_t stop[] = {v->ports[i][11], TTL_OPEN + 1};
            rs485_command(TTL_SELECT, stop, 2, NULL, &n);
        } else if (v->kind[i] == 2) {
            rs485_command(RS_CLOSE, NULL, 0, NULL, &n);
        }
    }
    return err;
}

void profile_boot(void)
{
    profile_t v;
    int i = latest(&v);
    if (i == -2) {
        boot_status = IO_ERROR;
        return;
    }
    if (i < 0) {
        memset(&v, 0, sizeof(v));
        v.magic = MAGIC;
    }
    /* 上电只恢复灯. 总线配置留在原来的槽里, 等用户点加载再占引脚和堆. */
    if (v.mask & KEEP_LED) {
        lab_lights(7, v.lights);
    }
    minutes = v.minutes;
    boots = ++v.boots;
    v.version++;
    v.crc = protocol_crc32((uint8_t *)&v, 124);
    profile_t check;
    if (!eeprom_half(i == 0, (uint8_t *)&v, true) ||
        latest(&check) < 0 || memcmp(&check, &v, sizeof(v))) {
        boot_status = IO_ERROR;
    }
}

static uint8_t profile(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    profile_t old = {0};
    int prev = latest(&old);
    if (prev == -2) {
        return IO_ERROR;
    }
    bool interval = n == 3 && p[0] == 3;
    if (interval || (n == 2 && p[0] == 1 && p[1] <= 15)) {
        /* 清除也提交一份空配置, 不需要单独擦掉两个槽. */
        profile_t next = {.magic = MAGIC, .version = old.version + 1};
        next.boots = old.boots;
        next.minutes = old.minutes;
        if (interval) {
            next = old;
            next.magic = MAGIC;
            next.version++;
            next.minutes = p[1] | (p[2] << 8);
            if (next.minutes > 1440) {
                return INVALID;
            }
        } else {
            snapshot(&next, p[1]);
        }
        next.crc = protocol_crc32((uint8_t *)&next, 124);
        if (!eeprom_half(prev == 0, (uint8_t *)&next, true) ||
            latest(&old) < 0 || memcmp(&old, &next, sizeof(old))) {
            return IO_ERROR;
        }
        minutes = next.minutes;
        if (interval) {
            history_reschedule();
        }
    } else if (n == 1 && p[0] == 2) {
        if (prev < 0 || !old.mask) {
            return ORDER;
        }
        uint8_t err = restore(&old);
        if (err) {
            return err;
        }
    } else if (n) {
        return INVALID;
    }
    memcpy(out, &old, 68);
    out[68] = boot_status;
    *size += 69;
    return OK;
}

/* 文件区以 256 B 为一页, 仅访问 ESP-AT 的 user_data 分区.
 * 复用原有的 SYSFLASH 操作, 不改 AT 固件和串口设置. */
uint8_t storage_command(unsigned cmd, const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    if (cmd == LAB_PROFILE) {
        return profile(p, n, out, size);
    }
    if (n < 3 || p[1] >= 48) {
        return INVALID;
    }
    uint32_t offset = ((unsigned)p[1] * 256 + p[2]) * ESP_PAGE;
    if (p[0] == 0 && n == 3) {
        if (!wifi_storage(LWESP_SYSFLASH_READ, offset, out, ESP_PAGE)) {
            return IO_ERROR;
        }
        *size += ESP_PAGE;
        return OK;
    }
    if (p[0] == 1 && n == 3 + ESP_PAGE) {
        memcpy(out, p + 3, ESP_PAGE);
        return wifi_storage(LWESP_SYSFLASH_WRITE, offset, out, ESP_PAGE) ? OK : IO_ERROR;
    }
    if (p[0] == 2 && n == 3 && offset % ESP_SECTOR == 0) {
        return wifi_storage(LWESP_SYSFLASH_ERASE, offset, NULL, ESP_SECTOR) ? OK : IO_ERROR;
    }
    return INVALID;
}
