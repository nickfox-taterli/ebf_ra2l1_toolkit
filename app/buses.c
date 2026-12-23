#include <string.h>
#include "buses.h"
#include "lab.h"
#include "pins.h"
#include "protocol.h"
#include "ra_delay.h"
#include "ra_gpio.h"

/* 低速调试总线. 传输前一次拿齐所有脚, 中途失败按原路归还.
 * 任意脚组合都能用, 不切换 SPI0 的记录盘或串口的 Pinmux. */
static bool borrow(const uint8_t *pins, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        if (!pins_take(pins[i], PIN_BUS)) {
            while (i) {
                pins_give(pins[--i], PIN_BUS);
            }
            return false;
        }
    }
    return true;
}

static void release(const uint8_t *pins, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        pins_give(pins[i], PIN_BUS);
    }
}

static void output(uint8_t pin, bool level, bool open_drain)
{
    ra_pin_cfg(&(ra_pin_cfg_t){
        .pin = pin, .dir_out = true, .level = level, .open_drain = open_drain,
    });
}

static uint8_t spi(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    if (n < 7 || n > 262 || p[4] > 3 || !p[5] || p[5] > 40) {
        return INVALID;
    }
    uint8_t clk = p[0], mosi = p[1], miso = p[2], cs = p[3];
    unsigned count = cs == 255 ? 3 : 4;
    bool idle = p[4] & 2;
    bool phase = p[4] & 1;
    if (!borrow(p, count)) {
        return BUSY;
    }
    if (count == 4) {
        output(cs, true, false);
    }
    output(clk, idle, false);
    output(mosi, false, false);
    if (count == 4) {
        ra_pin_write(cs, false);
    }
    ra_delay_us(p[5]);
    for (unsigned i = 6; i < n; i++) {
        uint8_t v = 0;
        for (unsigned mask = 128; mask; mask >>= 1) {
            if (phase) {
                ra_pin_write(clk, !idle);
            }
            ra_pin_write(mosi, p[i] & mask);
            ra_delay_us(p[5]);
            ra_pin_write(clk, phase ? idle : !idle);
            v = (v << 1) | ra_pin_read(miso);
            ra_delay_us(p[5]);
            if (!phase) {
                ra_pin_write(clk, idle);
            }
        }
        out[i - 6] = v;
    }
    if (count == 4) {
        ra_delay_us(p[5]);
        ra_pin_write(cs, true);
        ra_delay_us(p[5]);
    }
    release(p, count);
    *size += n - 6;
    return OK;
}

typedef struct {
    uint8_t scl;
    uint8_t sda;
    bool failed;
} wire_t;

static bool clock_high(wire_t *w)
{
    /* 从机可以延长低电平, 但接线错了也不能挂住 APP 任务. */
    ra_pin_write(w->scl, true);
    for (unsigned i = 0; i < 200; i++) {
        ra_delay_us(5);
        if (ra_pin_read(w->scl)) {
            return true;
        }
    }
    w->failed = true;
    return false;
}

static void start(wire_t *w)
{
    ra_pin_write(w->sda, true);
    ra_delay_us(5);
    if (!clock_high(w) || !ra_pin_read(w->sda)) {
        w->failed = true;
        return;
    }
    ra_pin_write(w->sda, false);
    ra_delay_us(5);
    ra_pin_write(w->scl, false);
}

static void stop(wire_t *w)
{
    ra_pin_write(w->sda, false);
    ra_delay_us(5);
    clock_high(w);
    ra_pin_write(w->sda, true);
    ra_delay_us(5);
}

static bool bit(wire_t *w, bool high)
{
    if (w->failed) {
        return true;
    }
    ra_pin_write(w->sda, high);
    ra_delay_us(5);
    if (!clock_high(w)) {
        return true;
    }
    bool v = ra_pin_read(w->sda);
    ra_pin_write(w->scl, false);
    return v;
}

static bool send_byte(wire_t *w, unsigned v)
{
    for (unsigned mask = 128; mask; mask >>= 1) {
        bit(w, v & mask);
    }
    return !bit(w, true);
}

static bool transfer(wire_t *w, unsigned addr, const uint8_t *tx, unsigned n, uint8_t *rx, unsigned read)
{
    bool ack = true;
    if (n || !read) {
        start(w);
        ack = send_byte(w, addr << 1);
        for (unsigned i = 0; i < n && ack; i++) {
            ack = send_byte(w, tx[i]);
        }
    }
    /* 写寄存器地址后用重复起始, 最后一个读字节回 NACK. */
    if (read && ack) {
        start(w);
        ack = send_byte(w, (addr << 1) | 1);
        for (unsigned i = 0; i < read && ack; i++) {
            uint8_t v = 0;
            for (unsigned j = 0; j < 8; j++) {
                v = (v << 1) | bit(w, true);
            }
            rx[i] = v;
            bit(w, i + 1 == read);
        }
    }
    stop(w);
    return ack && !w->failed;
}

uint8_t bus_command(unsigned cmd, const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    if (cmd == LAB_SPI) {
        return spi(p, n, out, size);
    }
    bool scan = cmd == LAB_BUS_SCAN;
    if (scan ? n != 2 : cmd != LAB_I2C || n < 4 || n > 132 || p[2] < 8 || p[2] > 119 || p[3] > 128) {
        return INVALID;
    }
    /* 配置芯片只由 storage.c 管理, 公开接口走实际引出的排针. */
    wire_t w = {.scl = p[0], .sda = p[1]};
    if (!borrow(p, 2)) {
        return BUSY;
    }
    output(w.scl, true, true);
    output(w.sda, true, true);
    if (scan) {
        unsigned found = 0;
        for (unsigned a = 8; a <= 119 && !w.failed; a++) {
            if (transfer(&w, a, NULL, 0, NULL, 0)) {
                out[found++] = a;
            }
        }
        *size += found;
    } else {
        out[0] = transfer(&w, p[2], p + 4, n - 4, out + 1, p[3]);
        *size += 1 + (out[0] ? p[3] : 0);
    }
    release(p, 2);
    return w.failed ? IO_ERROR : OK;
}

/* AT24C02C 的页是 8 B. 不跨页写, 每页之后等芯片重新应答. */
bool eeprom_half(uint8_t slot, uint8_t *data, bool write)
{
    wire_t w = {.scl = 0x40, .sda = 0x41};
    output(w.scl, true, true);
    output(w.sda, true, true);
    uint8_t base = slot * 128;
    if (!write) {
        return transfer(&w, 0x50, &base, 1, data, 128);
    }
    /* 计次也用双份配置. 没变化的页跳过, 不跟着每次启动重写. */
    uint8_t before[128];
    if (!transfer(&w, 0x50, &base, 1, before, sizeof(before))) {
        return false;
    }
    /* 最后写带序号的第一页. 掉电后任一半的 CRC 不对就用另一半. */
    for (unsigned i = 1; i <= 16; i++) {
        unsigned offset = (i % 16) * 8;
        if (!memcmp(before + offset, data + offset, 8)) {
            continue;
        }
        uint8_t page[9] = {base + offset};
        memcpy(page + 1, data + offset, 8);
        if (!transfer(&w, 0x50, page, 9, NULL, 0)) {
            return false;
        }
        uint32_t start_ms = ra_millis();
        while (!transfer(&w, 0x50, NULL, 0, NULL, 0)) {
            if (w.failed || ra_timeout(start_ms, 12)) {
                return false;
            }
        }
    }
    return true;
}
