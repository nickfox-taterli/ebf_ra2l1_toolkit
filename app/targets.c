#include "instruments.h"
#include "app_memory.h"
#include "pins.h"
#include "protocol.h"
#include "ra_clock.h"
#include "ra_gpio.h"
#include "ra_dtc.h"
#include "ra_irq.h"
#include "recorder.h"
#include "rules.h"
#include "stage.h"
#include <string.h>

/* 两种从机都走 J11. 主机在 STM32 或用户板上, 不能等 PC 往返以后再应答. */
static void give(unsigned count)
{
    while (count) {
        pins_give(0x10 + --count, PIN_BUS);
    }
}

static bool take(unsigned count)
{
    for (unsigned i = 0; i < count; i++) {
        if (!pins_take(0x10 + i, PIN_BUS)) {
            give(i);
            return false;
        }
    }
    return true;
}

#define I R_IIC1
enum { REG8, PORT8, TEMP16, IMU, EEPROM8 };
typedef struct {
    uint8_t address, kind, readonly, cursor;
    uint8_t map[256];
    unsigned rx, tx, starts, stops;
    int receive, transmit, event;
    bool dummy, index, sending;
    uint8_t page;
} iic_t;
static iic_t *iic;

static uint8_t next_index(const iic_t *s, bool writing)
{
    if (s->kind == PORT8) {
        return 0;
    }
    if (s->kind == TEMP16) {
        return s->cursor ^ 1;
    }
    if (s->kind == EEPROM8 && writing) {
        return s->page | ((s->cursor + 1) & 7);
    }
    return s->cursor + 1;
}

static void receive_byte(iic_t *s)
{
    uint8_t v = I->ICDRR;
    if (s->dummy) {
        /* TRM 26.3.6, 地址也进接收寄存器, 第一次读把它拿走. */
        s->dummy = false;
        s->index = s->kind != PORT8;
    } else if (s->index) {
        s->index = false;
        s->cursor = s->kind == TEMP16 ? (v & 3) * 2 : v;
        s->page = v & 0xf8;
    } else {
        uint8_t pos = s->cursor;
        bool locked = s->readonly || (s->kind == TEMP16 && pos < 2) ||
                      (s->kind == IMU && (pos == 0x75 || (pos >= 0x3b && pos <= 0x48)));
        if (!locked) {
            s->map[pos] = v;
        }
        s->cursor = next_index(s, true);
        s->rx++;
        uint8_t event[] = {pos, v};
        rule_event(RULE_IIC, 0, event, sizeof(event));
    }
}

static void receive_irq(void *ctx)
{
    iic_t *s = ctx;
    if (I->ICSR2 & 0x20) {
        receive_byte(s);
    }
    ra_irq_clear(s->receive);
}

static void transmit_irq(void *ctx)
{
    iic_t *s = ctx;
    if ((I->ICSR2 & 0x90) == 0x80 && (I->ICCR2 & 0x20)) {
        /* 寄存器有一级预装. 下次请求到达才确认上一字节进入移位器. */
        if (s->sending) {
            s->cursor = next_index(s, false);
            s->tx++;
        }
        s->sending = true;
        I->ICDRT = s->map[s->cursor];
    }
    ra_irq_clear(s->transmit);
}

static void event_irq(void *ctx)
{
    iic_t *s = ctx;
    uint8_t flags = I->ICSR2;
    if (flags & 4) {
        s->starts++;
        s->dummy = true;
        s->sending = false;
    }
    if (flags & 0x10) {
        /* TRM 26.3.5, 主机 NACK 后空读释放 SCL, 等 STOP 再清 NACKF. */
        (void)I->ICDRR;
    }
    if (flags & 8) {
        if (flags & 0x20) {
            receive_byte(s);
        }
        s->stops++;
        s->sending = false;
        s->dummy = true;
    }
    I->ICSR2 = flags & 8 ? 0 : flags & ~4u;
    ra_irq_clear(s->event);
}

static void stop_iic(iic_t *s)
{
    I->ICIER = 0;
    I->ICCR1 = 0x40;
    ra_irq_detach(s->receive);
    ra_irq_detach(s->transmit);
    ra_irq_detach(s->event);
    give(2);
    app_buffer_free(s);
    iic = NULL;
}

static uint8_t start_iic(const uint8_t *p, unsigned n)
{
    if (n != 260 || p[1] < 8 || p[1] > 119 || p[2] > EEPROM8 || p[3] > 1) {
        return INVALID;
    }
    if (iic || !take(2)) {
        return BUSY;
    }
    iic_t *s = app_buffer_alloc(sizeof(*s));
    if (!s) {
        give(2);
        return BUSY;
    }
    memset(s, 0, sizeof(*s));
    s->address = p[1];
    s->kind = p[2];
    s->readonly = p[3];
    s->dummy = true;
    memcpy(s->map, p + 4, 256);

    ra_module_clock('B', 8, false);
    I->ICCR1 = 0;
    I->ICCR1 = 0x40;
    I->ICCR1 = 0xc0;
    I->ICIER = 0;
    s->event = ra_irq_attach(RA_EVT_IIC1_EEI, event_irq, s, 0);
    s->receive = ra_irq_attach(RA_EVT_IIC1_RXI, receive_irq, s, 1);
    s->transmit = ra_irq_attach(RA_EVT_IIC1_TXI, transmit_irq, s, 1);
    if (s->receive < 0 || s->transmit < 0 || s->event < 0) {
        stop_iic(s);
        return BUSY;
    }
    for (unsigned i = 0; i < 2; i++) {
        ra_pin_cfg(&(ra_pin_cfg_t){.pin = 0x10 + i, .psel = RA_PSEL_IIC, .open_drain = true});
    }
    I->SAR[0].L = s->address << 1;
    I->SAR[0].U = 0;
    I->ICSER = 1;
    I->ICMR1 = 0;
    I->ICBRL = 0xff;
    I->ICBRH = 0xf0;
    I->ICMR3 = 0;
    I->ICFER = 0x70;
    I->ICSR2 = 0;
    iic = s;
    I->ICIER = 0xbc;
    I->ICCR1 = 0x80;
    return OK;
}

static uint8_t iic_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    if (n && p[0] == 1) {
        uint8_t err = start_iic(p, n);
        if (err) {
            return err;
        }
    } else if (n == 1 && !p[0]) {
        if (iic) {
            stop_iic(iic);
        }
    } else if (n >= 3 && p[0] == 2 && p[1] + n - 2 <= 256) {
        if (!iic) {
            return ORDER;
        }
        __disable_irq();
        memcpy(iic->map + p[1], p + 2, n - 2);
        __enable_irq();
    } else if (n == 1 && p[0] == 3) {
        if (!iic) {
            return ORDER;
        }
        __disable_irq();
        memcpy(out, iic->map, 256);
        __enable_irq();
        *size += 256;
        return OK;
    } else if (n) {
        return INVALID;
    }
    /* 前 4 B 是地址, 模板, 写保护和游标. 其余为收发字节和起止次数. */
    uint32_t state[5] = {0};
    if (iic) {
        memcpy(state, iic, 4);
        memcpy(state + 1, &iic->rx, 16);
    }
    memcpy(out, state, sizeof(state));
    *size += sizeof(state);
    return OK;
}

/* SPI 按字节循环预装回复, 片选拉高不丢当前进度. 主机要读出的首字节
 * 必须在 SCK 到来之前就绪. RX 是独立的最近 128 B 快照, 查询不消费. */
#define S R_SPI0
typedef struct {
    ra_dtc_info_t transfer;
    int irq, transmit;
    uint8_t mode, count, index, errors;
    uint32_t received;
    uint8_t rx[128];
    uint8_t tx[];
} spi_t;
static spi_t *spi;

bool spi_target_active(void)
{
    return spi != NULL;
}

/* TRM 28.3.9, 关闭 SPE 不会清 SPRF 和错误位. 若从机欠载还留着 MODF,
 * 接下来切回 Flash 主机时写 SPE 会被忽略. 关中断和传输后再清残留. */
static void reset_spi_status(void)
{
    if (S->SPSR & 0x80) {
        (void)S->SPDR_BY;
    }
    S->SPSR = 0xa0;
}

static void spi_irq(void *ctx)
{
    spi_t *s = ctx;
    uint8_t data = S->SPDR_BY;
    s->rx[s->received++ & 127] = data;
    if (++s->index == s->count) {
        s->index = 0;
    }
    uint8_t errors = S->SPSR & 0x1d;
    if (errors) {
        s->errors |= errors;
        S->SPSR = 0xa0;
    }
    rule_event(RULE_SPI, 0, &data, 1);
    ra_irq_clear(s->irq);
}

static void spi_tx_irq(void *ctx)
{
    /* 正常情况下每次 SPTI 都由重复模式 DTC 接走, CPU 不需要补数据. */
    spi_t *s = ctx;
    ra_irq_clear(s->transmit);
}

static uint8_t start_spi(const uint8_t *p, unsigned n)
{
    if (n < 3 || n > 130 || p[1] > 3) {
        return INVALID;
    }
    if (spi || recorder_bytes() || !take(4)) {
        return BUSY;
    }
    spi_t *s = app_buffer_alloc(sizeof(*s) + n - 2);
    if (!s) {
        give(4);
        return BUSY;
    }
    memset(s, 0, sizeof(*s));
    s->mode = p[1];
    s->count = n - 2;
    memcpy(s->tx, p + 2, n - 2);
    s->irq = ra_irq_attach(RA_EVT_SPI0_SPRI, spi_irq, s, 0);
    s->transmit = ra_irq_attach(RA_EVT_SPI0_SPTI, spi_tx_irq, s, 0);
    /* 字节还在移出时就预装下一字节, 不必等接收中断后赶在下一拍前写 SPDR. */
    const ra_dtc_xfer_t tx = {
        .mode = RA_DTC_MODE_REPEAT,
        .size = RA_DTC_SIZE_BYTE,
        .src = s->tx,
        .src_addr = RA_DTC_ADDR_INC,
        .src_is_repeat = true,
        .dst = (void *)&S->SPDR_BY,
        .count = s->count,
    };
    if (s->irq < 0 || s->transmit < 0 ||
        ra_dtc_setup(s->transmit, &s->transfer, &tx, 1) != RA_OK ||
        ra_dtc_enable(s->transmit) != RA_OK) {
        ra_irq_detach(s->transmit);
        ra_irq_detach(s->irq);
        app_buffer_free(s);
        give(4);
        return BUSY;
    }
    /* 切走 SPI0 前挂载一次, 之后查询日志状态只读 RAM 里的计数. */
    uint8_t status[36];
    unsigned length = 0;
    recorder_command(LOG_STATUS, NULL, 0, status, &length);
    stage_disconnect();
    S->SPDCR = 0x40;
    S->SSLP = 0;
    S->SPPCR = 0;
    S->SPCR2 = 0;
    S->SPCR3 = 0;
    S->SPCMD[0] = 0x0700 | s->mode;
    reset_spi_status();
    for (unsigned i = 0; i < 4; i++) {
        ra_pin_cfg(&(ra_pin_cfg_t){.pin = 0x10 + i, .psel = RA_PSEL_SPI, .pull_up = i == 3});
    }
    spi = s;
    S->SPCR = 0xe0;
    return OK;
}

uint8_t target_command(unsigned cmd, const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    if (cmd == LAB_IIC_TARGET) {
        return iic_command(p, n, out, size);
    }
    if (n && p[0] == 1) {
        uint8_t err = start_spi(p, n);
        if (err) {
            return err;
        }
    } else if (n == 1 && !p[0]) {
        if (spi) {
            S->SPCR = 0;
            ra_irq_detach(spi->transmit);
            ra_irq_detach(spi->irq);
            reset_spi_status();
            give(4);
            app_buffer_free(spi);
            spi = NULL;
            if (!stage_reconnect()) {
                return IO_ERROR;
            }
        }
    } else if (n) {
        return INVALID;
    }
    memset(out, 0, 8);
    *size += 8;
    if (spi) {
        __disable_irq();
        memcpy(out, &spi->mode, 8);
        out[3] |= S->SPSR & 0x1d;
        unsigned count = spi->received > 128 ? 128 : spi->received;
        for (unsigned i = 0; i < count; i++) {
            out[8 + i] = spi->rx[(spi->received - count + i) & 127];
        }
        __enable_irq();
        *size += count;
    }
    return OK;
}
