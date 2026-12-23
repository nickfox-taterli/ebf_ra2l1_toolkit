#include "rules.h"
#include "storage.h"
#include "app_memory.h"
#include "can.h"
#include "rs485.h"
#include "recorder.h"
#include "timing.h"
#include "protocol.h"
#include "ra_delay.h"
#include "ra_clock.h"
#include <string.h>

/* TRM 37.3, 37.13. 首块留给 Boot, 1..4 放规则, 5..7 循环记运行快照.
 * 名称和编译后的动作一起校验. 擦写 Data Flash 时可从 Code Flash 取指,
 * 只在写保护解锁序列里短暂关中断. */
#define F R_FACI_LP
#define READ_BASE 0x40100000u
#define PE_BASE 0xfe000000u
#define PAGE 1024u
#define HEADER 36u
_Static_assert(RA_CLK_ICLK_HZ == 48000000u, "check PCKA");

static void mode(uint8_t value)
{
    uint32_t saved = __get_PRIMASK();
    __disable_irq();
    F->FPR = 0xa5;
    F->FPMCR = value;
    F->FPMCR = (uint8_t)~value;
    F->FPMCR = value;
    (void)F->FPMCR;
    __set_PRIMASK(saved);
}

static bool command(uint8_t op)
{
    uint32_t start = ra_millis();
    F->FCR = 0x80 | op;
    while (!F->FSTATR1_b.FRDY && !ra_timeout(start, 100)) {
    }
    bool ready = F->FSTATR1_b.FRDY;
    F->FCR = op;
    F->FCR = 0;
    while (F->FSTATR1_b.FRDY && !ra_timeout(start, 120)) {
    }
    if (ready && !F->FSTATR1_b.FRDY && !(F->FSTATR2 & 0x37)) {
        return true;
    }
    F->FRESETR = 1;
    F->FRESETR = 0;
    return false;
}

static void address(uint32_t a)
{
    F->FSARH = a >> 16;
    F->FSARL = a;
}

static bool program(unsigned slot, unsigned offset, const uint8_t *data, unsigned n)
{
    if (!slot || slot > 7 || offset + n > PAGE || F->FENTRYR_MF4) {
        return false;
    }
    uint32_t base = PE_BASE + PAGE * slot;
    uint32_t last = base + PAGE - 1;
    F->FENTRYR_MF4 = 0xaa80;
    ra_delay_us(2);
    if (F->FENTRYR_MF4 != 0x80) {
        return false;
    }
    mode(0x10);
    ra_delay_us(3);
    F->FISR_b.PCKA = 0x27;
    F->FASR = 0;
    address(base);
    F->FEARH = last >> 16;
    F->FEARL = last;
    bool ok = offset != 0 || command(4);
    /* 先写内容再写标识, 中途复位时不执行半条规则. */
    for (unsigned i = 0; ok && i < n; i++) {
        unsigned at = (i + 4) % n;
        if (data[at] != 255) {
            address(base + offset + at);
            F->FWBL0 = data[at];
            ok = command(1);
        }
    }
    mode(8);
    ra_delay_us(20);
    F->FENTRYR_MF4 = 0xaa00;
    uint32_t start = ra_millis();
    while (F->FENTRYR_MF4 && !ra_timeout(start, 10)) {
    }
    return ok && !F->FENTRYR_MF4;
}

/* RUL1 | CRC32 | 长度 u16 | 名称长度 u8 | 保留 u8 | 名称 24 B | 指令.
 * CRC 从长度算起, 无效块仅显示为损坏, 不允许加载. */
static bool valid(const uint8_t *p)
{
    unsigned n = p[8] | (p[9] << 8);
    uint32_t crc;
    memcpy(&crc, p + 4, 4);
    return !memcmp(p, "RUL1", 4) && n && n <= PAGE - HEADER && p[10] && p[10] <= 24 &&
           crc == protocol_crc32(p + 8, HEADER - 8 + n);
}

static const uint8_t *block(unsigned slot)
{
    return (const uint8_t *)(READ_BASE + PAGE * slot);
}

uint8_t preset_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    if (F->FENTRYR_MF4) {
        return IO_ERROR;
    }
    if (!n) {
        for (unsigned i = 1; i <= 7; i++) {
            const uint8_t *s = block(i);
            memcpy(out, s, HEADER);
            if (!valid(s)) {
                memset(out, 0, HEADER);
                out[0] = i > 4 ? 2 : s[0] == 255 ? 0 : 1;
            }
            out += HEADER;
            *size += HEADER;
        }
        return OK;
    }
    if (n < 2 || !p[0] || p[0] > 7) {
        return INVALID;
    }
    const uint8_t *s = block(p[0]);
    if (n == 2 && p[1] == 1) {
        if (!valid(s)) {
            return ORDER;
        }
        return rule_command(s + HEADER, s[8] | (s[9] << 8), out, size);
    }
    /* 老板子可能还在最后三块存了规则, 仍能运行和主动删除. */
    if (p[0] > 4 && (!valid(s) || p[1] != 0)) {
        return INVALID;
    }
    if (n == 2 && p[1] == 0) {
        return program(p[0], 0, NULL, 0) && s[0] == 255 ? OK : IO_ERROR;
    }
    const uint8_t *image = p + 2;
    if (n <= HEADER + 2 || n > PAGE + 2 || p[1] != 2 ||
        n != 2 + HEADER + image[8] + (image[9] << 8) || !valid(image)) {
        return INVALID;
    }
    return program(p[0], 0, image, n - 2) && !memcmp(s, image, n - 2) ? OK : IO_ERROR;
}

/* 每条 64 B, 末尾 CRC, 起始标志最后写. 跨块时只淘汰最老一块.
 * 重新上电直接扫描, 省下常驻 RAM 和单独维护的索引页. */
#define HISTORY_MAGIC 0x31545348u
#define PER_PAGE 16u
#define RECORDS (3u * PER_PAGE)
typedef struct {
    uint32_t magic, sequence, boot, ms;
    uint32_t free, minimum, can_rx, can_tx, can_lost;
    uint32_t rs_rx, rs_tx, ttl_rx, ttl_tx, serial_lost;
    uint32_t automatic, crc;
} history_t;
_Static_assert(sizeof(history_t) == 64, "history size");

static uint32_t last_save;
static uint8_t last_error;

static const history_t *record(unsigned i)
{
    return (const history_t *)block(5) + i;
}

static bool intact(const history_t *r)
{
    return r->magic == HISTORY_MAGIC && r->crc == protocol_crc32((const uint8_t *)r, 60);
}

static bool empty(const history_t *r)
{
    const uint8_t *p = (const uint8_t *)r;
    for (unsigned i = 0; i < sizeof(*r); i++) {
        if (p[i] != 255) {
            return false;
        }
    }
    return true;
}

static void measure(history_t *r)
{
    uint8_t buf[195];
    unsigned length = 0;
    r->magic = HISTORY_MAGIC;
    r->boot = profile_boots();
    r->ms = ra_millis();
    app_memory_read(buf, 0);
    memcpy(&r->free, buf + 4, 8);
    can_command(CAN_STATUS, NULL, 0, buf, &length);
    memcpy(&r->can_rx, buf, 8);
    uint32_t losses[3];
    memcpy(losses, buf + 12, sizeof(losses));
    r->can_lost = losses[0] + losses[1] + losses[2];
    length = 0;
    rs485_command(SERIAL_LIST, NULL, 0, buf, &length);
    for (unsigned i = 0; i < 3; i++) {
        const uint8_t *p = buf + 65 * i;
        if (!p[0]) {
            continue;
        }
        uint32_t counts[3];
        memcpy(counts, p + 21, sizeof(counts));
        if (p[0] == 1) {
            r->ttl_rx += counts[0];
            r->ttl_tx += counts[1];
        } else {
            r->rs_rx = counts[0];
            r->rs_tx = counts[1];
        }
        r->serial_lost += counts[2];
    }
}

static uint8_t append(bool automatic)
{
    if (F->FENTRYR_MF4 || timing_adc_busy() || recorder_bytes()) {
        return BUSY;
    }
    history_t r = {.automatic = automatic};
    unsigned next = 0;
    for (unsigned i = 0; i < RECORDS; i++) {
        const history_t *s = record(i);
        if (intact(s) && (!r.sequence || (int32_t)(s->sequence - r.sequence) > 0)) {
            r.sequence = s->sequence;
            next = (i + 1) % RECORDS;
        }
    }
    /* 遇到没写完的条目就跳过. 块头有老规则时保留, 等用户主动清理. */
    while (next % PER_PAGE && !empty(record(next))) {
        next = (next + 1) % RECORDS;
    }
    if (!(next % PER_PAGE) && !empty(record(next)) && record(next)->magic != HISTORY_MAGIC) {
        return ORDER;
    }
    measure(&r);
    r.sequence++;
    r.crc = protocol_crc32((const uint8_t *)&r, 60);
    if (!program(5 + next / PER_PAGE, next % PER_PAGE * sizeof(r), (const uint8_t *)&r, sizeof(r)) ||
        memcmp(&r, record(next), sizeof(r))) {
        return IO_ERROR;
    }
    last_save = r.ms;
    return OK;
}

void history_reschedule(void)
{
    last_save = ra_millis();
    last_error = OK;
}

void history_poll(void)
{
    uint32_t period = profile_minutes() * 60000u;
    if (period && ra_timeout(last_save, period)) {
        last_error = append(true);
        if (last_error != BUSY) {
            last_save = ra_millis();
        }
    }
}

uint8_t history_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    if (F->FENTRYR_MF4) {
        return BUSY;
    }
    if (n == 4 && !memcmp(p, "HCLR", 4)) {
        if (timing_adc_busy() || recorder_bytes()) {
            return BUSY;
        }
        /* 只清自己的块. 有旧规则时连同一块里剩下的字节都不要动. */
        for (unsigned i = 0; i < RECORDS; i += PER_PAGE) {
            if (record(i)->magic == HISTORY_MAGIC &&
                (!program(5 + i / PER_PAGE, 0, NULL, 0) || !empty(record(i)))) {
                return IO_ERROR;
            }
        }
        history_reschedule();
    } else if (n == 1 && p[0] == 1) {
        last_error = append(false);
        if (last_error) {
            return last_error;
        }
    } else if (n == 2 && p[0] == 2 && p[1] < RECORDS / 4) {
        /* 协议一包最多装四条. 无效或没写完的都补零. */
        for (unsigned i = p[1] * 4; i < p[1] * 4u + 4; i++) {
            const history_t *s = record(i);
            if (intact(s)) {
                memcpy(out, s, sizeof(*s));
            } else {
                memset(out, 0, sizeof(*s));
            }
            out += sizeof(*s);
            *size += sizeof(*s);
        }
        return OK;
    } else if (n) {
        return INVALID;
    }
    history_t live = {0};
    measure(&live);
    uint32_t meta[] = {profile_minutes(), last_error, RECORDS};
    memcpy(out, meta, sizeof(meta));
    memcpy(out + sizeof(meta), &live, sizeof(live));
    *size += sizeof(meta) + sizeof(live);
    return OK;
}
