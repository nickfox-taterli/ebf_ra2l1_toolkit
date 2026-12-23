#include "recorder.h"
#include "rs485.h"
#include "pins.h"
#include "app_memory.h"
#include "board_config.h"
#include "protocol.h"
#include "ra_delay.h"
#include "ra_dtc.h"
#include "ra_irq.h"
#include <string.h>

/* SCI9 接 MAX3485. P600 拉高才驱动总线, 最后一位发完由 TEI 拉低. */
#define CAP 256
#define QUEUE 544
#define DIR BOARD_RS485_DIR_PIN
/* 启动包偏移 10. 单向模式不挂另一根引脚, 也不使能对应的收发器. */
#define ECHO 1u
#define RX_ONLY 2u
#define TX_ONLY 4u
#define TIE 0x80u
#define TEIE 0x04u

typedef struct {
    uint32_t baud;
    uint8_t parity;
    uint8_t stop;
    uint8_t bits;
    uint8_t slave;
    uint16_t gap;
    uint8_t flags;
    uint8_t route; /* TTL 借用原来的高字节, 485 仍填 0. */
} settings_t;

_Static_assert(sizeof(settings_t) == 12, "RS485 settings size");

/* 每个活动通道申请一份, 停止时独立归还. */
typedef struct {
    uint8_t tx[CAP];
    uint8_t rx[CAP];
    uint8_t queue[QUEUE];
    uint16_t holding[16];
} buffers_t;

/* 收发中断和 DTC 用的上下文跟数据放在同一块堆里.
 * 端口没开时只保留指针, 关掉时先拆掉全部中断, 再还内存. */
typedef struct {
    buffers_t buffers;
    ra_sci_t bus;
    ra_dtc_info_t transfer;
    settings_t config;

    /* 方向切换由中断负责. busy 清零前不能改写 tx. */
    int txi;
    int tei;
    /* 只有 SCI9 的板载 485 需要切方向. */
    bool ttl;
    uint8_t route;
    uint8_t channel;
    uint8_t idle_scr;
    bool ready;
    bool running;
    bool repeating;
    volatile bool busy;
    uint16_t tx_len;
    volatile uint16_t pos;
    volatile uint32_t sent;
    uint32_t deadline;

    /* rx 拼一帧, queue 存已经分好包的收发记录. */
    uint16_t rx_len;
    uint16_t first;
    uint16_t used;
    uint32_t last;
    bool truncated;
    bool receiving_dtc;

    uint32_t due;
    uint32_t period;
    uint32_t remaining;

    /* 收发量按字节算, 丢包和错过的周期按次数算. */
    uint32_t received;
    uint32_t lost;
    uint32_t skipped;
    uint32_t bad_crc;
} port_t;

static const uint8_t channels[] = {0, 3, BOARD_RS485_SCI_CH};
#define PORT_COUNT (sizeof(channels) / sizeof(channels[0]))
static port_t *ports[PORT_COUNT];
_Static_assert(PORT_COUNT * 65 <= 262, "serial list reply");

static port_t **entry(int channel)
{
    for (unsigned i = 0; i < PORT_COUNT; i++) {
        if (channels[i] == channel) {
            return &ports[i];
        }
    }
    return NULL;
}

static port_t *find_port(int channel)
{
    port_t **slot = entry(channel);
    return slot ? *slot : NULL;
}

static unsigned buffer_bytes(bool ttl)
{
    unsigned n = 0;
    for (unsigned i = 0; i < PORT_COUNT; i++) {
        if (ports[i] && ports[i]->ttl == ttl) {
            n += sizeof(port_t);
        }
    }
    return n;
}

unsigned rs485_buffer_bytes(void)
{
    return buffer_bytes(false);
}

unsigned ttl_buffer_bytes(void)
{
    return buffer_bytes(true);
}

static void direction(port_t *port, bool send)
{
    if (!port->ttl) {
        ra_pin_write(DIR, send);
    }
}

/* TXI 只说明数据寄存器腾出来了. 最后一字节写入后换 TEI,
 * 等移位寄存器也空了再切回接收, 否则最后的停止位会被截掉. */
static void fill(void *context)
{
    port_t *port = context;
    ra_irq_clear(port->txi);
    if (!port->busy) {
        return;
    }
    if (port->pos < port->tx_len) {
        port->bus.regs->TDR = port->buffers.tx[port->pos++];
    }
    if (port->pos == port->tx_len) {
        port->bus.regs->SCR = port->idle_scr | TEIE;
    }
}

static void finish(void *context)
{
    port_t *port = context;
    port->bus.regs->SCR = port->idle_scr;
    direction(port, false);
    ra_irq_clear(port->tei);
    if (port->busy) {
        port->sent += port->tx_len;
    }
    port->busy = false;
}

void rs485_init(void)
{
    const ra_pin_cfg_t dir = {
        .pin = DIR,
        .dir_out = true,
        .level = false,
    };
    ra_pin_cfg(&dir);
}

static bool setup(port_t *port)
{
    const ra_pin_cfg_t pins[] = {
        {
            .pin = BOARD_RS485_TX_PIN,
            .psel = RA_PSEL_SCI_C,
            .dir_out = true,
            .level = true,
        },
        {
            .pin = BOARD_RS485_RX_PIN,
            .psel = RA_PSEL_SCI_C,
        },
    };
    ra_event_t tx_event = RA_EVT_SCI9_TXI;
    ra_event_t end_event = RA_EVT_SCI9_TEI;
    if (port->channel == 0) {
        tx_event = RA_EVT_SCI0_TXI;
        end_event = RA_EVT_SCI0_TEI;
    } else if (port->channel == 3) {
        tx_event = RA_EVT_SCI3_TXI;
        end_event = RA_EVT_SCI3_TEI;
    }
    port->txi = port->tei = -1;
    if (port->idle_scr & 0x20u) {
        port->txi = ra_irq_attach(tx_event, fill, port, 1);
        port->tei = ra_irq_attach(end_event, finish, port, 1);
        if (port->txi < 0 || port->tei < 0) {
            return false;
        }
    }
    if (!port->ttl) {
        for (unsigned i = 0; i < 2; i++) {
            if (ra_pin_cfg(pins + i) != RA_OK) {
                return false;
            }
        }
    }
    bool receive = (port->idle_scr & 0x10u) != 0;
    return ra_sci_init(&port->bus, port->channel, 115200, receive) == RA_OK;
}

static void release(port_t *port)
{
    /* 此时已等到最后一位移出, 或启动失败. 先关中断再放掉上下文.
     * 下一次可能换串口, 不能留下指向旧通道的跳板. */
    if (port->ready) {
        port->bus.regs->SCR = 0;
        ra_irq_detach(port->bus.irq_rxi);
        port->receiving_dtc = false;
        ra_irq_detach(port->bus.irq_eri);
    }
    ra_irq_detach(port->txi);
    ra_irq_detach(port->tei);
    port->txi = -1;
    port->tei = -1;
    port->ready = false;
    if (port->ttl) {
        pins_ttl(port->route, false, port->idle_scr & 0x20u, port->idle_scr & 0x10u);
    } else {
        /* PMOD1 也能用 SCI9. 先解除 P601/P602 的复用, 防止两个 RX 同时接进来. */
        const ra_pin_cfg_t rx = {.pin = BOARD_RS485_RX_PIN};
        const ra_pin_cfg_t tx = {.pin = BOARD_RS485_TX_PIN, .dir_out = true, .level = true};
        ra_pin_cfg(&rx);
        ra_pin_cfg(&tx);
    }
    *entry(port->channel) = NULL;
    app_buffer_free(port);
}

/* 1 Mbaud 时两个字节只隔 10 us. 高速口让 DTC 直接填本路的分包缓冲,
 * 用普通模式, 收满后自动交给原来的 RXI 环, 不绕回来覆盖帧头. */
static void arm_receive(port_t *port)
{
    if (port->config.baud < 230400 || !(port->idle_scr & 0x10u)) {
        return;
    }
    ra_sci_t *bus = &port->bus;
    const ra_dtc_xfer_t x = {
        .mode = RA_DTC_MODE_NORMAL,
        .size = RA_DTC_SIZE_BYTE,
        .src = (const void *)&bus->regs->RDR,
        .dst = port->buffers.rx,
        .dst_addr = RA_DTC_ADDR_INC,
        .count = CAP,
    };

    /* 只在没发数据时调用, 避免和 TXI/TEI 同时改 SCR. 帧头已经进了
     * 中断环就整帧沿用中断, 否则后来的字节会排在帧头前面. */
    uint8_t scr = bus->regs->SCR;
    bus->regs->SCR_b.RIE = 0;
    if (bus->rx_head == bus->rx_tail && !(bus->regs->SSR & R_SCI0_SSR_RDRF_Msk)) {
        port->receiving_dtc = ra_dtc_setup(bus->irq_rxi, &port->transfer, &x, 1) == RA_OK &&
                              ra_dtc_enable(bus->irq_rxi) == RA_OK;
    }
    bus->regs->SCR = scr;
}

static void update_receive(port_t *port, uint32_t now)
{
    unsigned count = CAP - ra_dtc_remaining(&port->transfer);
    __DMB();
    if (count != port->rx_len) {
        port->received += count - port->rx_len;
        port->rx_len = count;
        port->last = now;
    }
}

static uint8_t configure(port_t *port, settings_t c)
{
    if (!port->ready) {
        port->ready = setup(port);
    }
    if (!port->ready) {
        return IO_ERROR;
    }
    port->bus.regs->SCR = 0;
    if (ra_sci_set_baud(&port->bus, c.baud) != RA_OK) {
        if (port->running) {
            port->bus.regs->SCR = port->idle_scr;
        }
        return INVALID;
    }

    if (port->receiving_dtc) {
        ra_dtc_disable(port->bus.irq_rxi);
        port->receiving_dtc = false;
    }
    /* 低两位是刚选好的时钟分频. 只改数据位, 校验和停止位. */
    uint8_t format = port->bus.regs->SMR & 3;
    if (c.bits == 7) {
        format |= 0x40;
    }
    if (c.parity == 1) {
        format |= 0x30;
    } else if (c.parity == 2) {
        format |= 0x20;
    }
    if (c.stop == 2) {
        format |= 0x08;
    }

    port->bus.regs->SMR = format;
    ra_delay_us(1000000 / c.baud + 1);
    ra_sci_rx_clear(&port->bus);
    port->bus.rx_error = 0;
    port->bus.rx_overrun = 0;
    /* 自动分包按每字符最多 12 位估算 3.5 个字符时间, 再留毫秒轮询余量. */
    if (!c.gap) {
        c.gap = 2 + 42000 / c.baud;
    }
    port->config = c;
    /* 重新配置就从一段新记录开始, 不把旧波特率下收到的半帧拼进来. */
    port->first = 0;
    port->used = 0;
    port->rx_len = 0;
    port->received = 0;
    port->sent = 0;
    port->lost = 0;
    port->skipped = 0;
    port->bad_crc = 0;
    port->period = 0;
    port->remaining = 0;
    port->repeating = false;
    port->truncated = false;
    memset(port->buffers.holding, 0, sizeof(port->buffers.holding));
    port->running = true;
    arm_receive(port);
    port->bus.regs->SCR = port->idle_scr;
    return OK;
}

static uint8_t start(port_t **slot, settings_t c, bool use_ttl)
{
    bool single = c.flags == RX_ONLY || c.flags == TX_ONLY;
    if (c.baud < 1200 || c.baud > 1000000 || c.parity > 2 || c.stop < 1 || c.stop > 2 ||
        c.bits < 7 || c.bits > 8 || c.slave > 247 || (c.flags > ECHO && !single) || c.gap > 1000 ||
        c.route >= TTL_ROUTE_COUNT || (!use_ttl && (c.route || single)) ||
        (c.slave && (c.flags || c.bits != 8))) {
        return INVALID;
    }
    port_t *port = *slot;
    if (port) {
        /* 只改速率和格式就复用这一块, 不在中断还开着时搬家. */
        if (port->busy || port->ttl != use_ttl || c.route != port->route ||
            ((port->config.flags ^ c.flags) & (RX_ONLY | TX_ONLY))) {
            return BUSY;
        }
        return configure(port, c);
    }
    port = app_buffer_alloc(sizeof(*port));
    if (!port) {
        return BUSY;
    }
    memset(port, 0, sizeof(*port));
    bool tx = !(c.flags & RX_ONLY);
    bool rx = !(c.flags & TX_ONLY);
    int selected = use_ttl ? pins_ttl(c.route, true, tx, rx) : BOARD_RS485_SCI_CH;
    if (selected < 0) {
        app_buffer_free(port);
        return BUSY;
    }
    /* TE 开发送, RE 和 RIE 开中断接收. */
    port->idle_scr = (tx ? 0x20u : 0) | (rx ? 0x50u : 0);
    port->channel = selected;
    port->route = c.route;
    port->ttl = use_ttl;
    uint8_t result = configure(port, c);
    if (result == OK) {
        *slot = port;
    } else {
        release(port);
    }
    return result;
}

/* 先存整包, 空间不足时整包丢掉并计数. 读记录不影响从站应答. */
static void put(port_t *port, uint8_t v)
{
    port->buffers.queue[(port->first + port->used++) % QUEUE] = v;
}

static uint8_t get(port_t *port)
{
    uint8_t v = port->buffers.queue[port->first];
    port->first = (port->first + 1) % QUEUE;
    port->used--;
    return v;
}

static void record(port_t *port, const uint8_t *p, unsigned n, bool sending, uint32_t ms)
{
    /* 网页队列满了也照常存档. */
    recorder_put(port->ttl ? SOURCE_TTL : SOURCE_RS485, (port->route << 4) | sending, p, n);
    if (port->used + n + 6 > QUEUE) {
        port->lost++;
        return;
    }
    put(port, n);
    put(port, (n >> 8) | (sending ? 0x80 : 0));
    for (unsigned i = 0; i < 4; i++) {
        put(port, ms >> (8 * i));
    }
    for (unsigned i = 0; i < n; i++) {
        put(port, p[i]);
    }
}

static void send_now(port_t *port)
{
    uint32_t now = ra_millis();
    port->deadline = now + 20 + 13000 * port->tx_len / port->config.baud;
    port->pos = 1;
    port->busy = true;
    direction(port, true);
    ra_delay_us(1);
    port->bus.regs->SCR = port->idle_scr | TIE;
    /* 这几路都没开 FIFO. 手动写首字节, 之后才会有 TXI. */
    port->bus.regs->TDR = port->buffers.tx[0];
    record(port, port->buffers.tx, port->tx_len, true, now);
}

static uint16_t crc16(const uint8_t *data, unsigned n)
{
    uint16_t crc = 0xffff;
    while (n--) {
        crc ^= *data++;
        for (unsigned i = 0; i < 8; i++) {
            crc = (crc >> 1) ^ ((crc & 1) ? 0xa001 : 0);
        }
    }
    return crc;
}

/* RTU 地址和寄存器按高字节在前解析. CRC 则是低字节先发. */
static uint16_t be(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8) | p[1];
}

/* 模拟从站只用 16 个 RAM 寄存器, 重新启动 485 即清零. */
static void respond(port_t *port)
{
    const uint8_t *rx = port->buffers.rx;
    uint8_t *tx = port->buffers.tx;
    uint16_t *holding = port->buffers.holding;

    if (port->rx_len < 4 || rx[0] != port->config.slave) {
        return;
    }
    if (crc16(rx, port->rx_len)) {
        port->bad_crc++;
        return;
    }
    uint8_t error = 0;
    uint16_t addr = be(rx + 2);
    uint16_t num = port->rx_len >= 8 ? be(rx + 4) : 0;
    tx[0] = rx[0];
    tx[1] = rx[1];
    /* 06 的第二个字是要写的值. 03 和 10 的同一位置放的是寄存器数量. */
    if (rx[1] != 3 && rx[1] != 6 && rx[1] != 16) {
        error = 1;
    } else if (rx[1] == 16 && (port->rx_len < 11 || port->rx_len != 9u + 2u * num || rx[6] != 2u * num)) {
        error = 3;
    } else if (rx[1] != 16 && port->rx_len != 8) {
        error = 3;
    } else if (rx[1] != 6 && !num) {
        error = 3;
    } else if (addr >= 16 || (rx[1] != 6 && addr + num > 16)) {
        error = 2;
    } else if (rx[1] == 3) {
        tx[2] = num * 2;
        for (unsigned i = 0; i < num; i++) {
            tx[3 + 2 * i] = holding[addr + i] >> 8;
            tx[4 + 2 * i] = holding[addr + i];
        }
        port->tx_len = 3 + 2 * num;
    } else {
        if (rx[1] == 6) {
            holding[addr] = num;
        } else {
            for (unsigned i = 0; i < num; i++) {
                holding[addr + i] = be(rx + 7 + 2 * i);
            }
        }
        memcpy(tx, rx, 6);
        port->tx_len = 6;
    }
    if (error) {
        tx[1] |= 0x80;
        tx[2] = error;
        port->tx_len = 3;
    }
    uint16_t crc = crc16(tx, port->tx_len);
    tx[port->tx_len++] = crc;
    tx[port->tx_len++] = crc >> 8;
    send_now(port);
}

static void poll_port(port_t *port)
{
    if (!port->running) {
        return;
    }
    uint8_t *rx = port->buffers.rx;
    uint32_t now = ra_millis();
    /* TEI 异常时也要释放总线, 不能让方向脚一直停在发送状态. */
    if (port->busy && (int32_t)(now - port->deadline) >= 0) {
        port->bus.regs->SCR = port->idle_scr;
        direction(port, false);
        port->busy = false;
        port->skipped++;
    }

    if (port->receiving_dtc) {
        update_receive(port, now);
        if (port->rx_len == CAP || (port->rx_len && now - port->last >= port->config.gap)) {
            /* 看见空闲到取回缓冲之间可能又来数据, 停稳后重读一次计数. */
            ra_dtc_disable(port->bus.irq_rxi);
            port->receiving_dtc = false;
            update_receive(port, now);
        }
    }
    /* 长数据流可以分块显示, 但绝不能拿最后一个片段当作完整命令去应答. */
    uint8_t bytes[32];
    /* 每轮最多拿一圈, 持续高速输入时也让其它通道和主机命令轮到. */
    bool use_ring = !port->receiving_dtc && (port->idle_scr & 0x10u);
    for (unsigned pos = 0; use_ring && pos < RA_SCI_RXBUF_SIZE; pos += sizeof(bytes)) {
        int n = ra_sci_read(&port->bus, bytes, sizeof(bytes));
        if (n <= 0) {
            break;
        }
        port->last = now;
        port->received += n;
        for (int i = 0; i < n; i++) {
            if (port->rx_len == CAP) {
                record(port, rx, port->rx_len, false, port->last);
                port->rx_len = 0;
                port->truncated = true;
            }
            rx[port->rx_len++] = bytes[i];
        }
    }
    if (port->rx_len && now - port->last >= port->config.gap) {
        record(port, rx, port->rx_len, false, port->last);
        if (!port->busy && !port->truncated) {
            if (port->config.slave) {
                respond(port);
            }
            if (port->config.flags & ECHO) {
                memcpy(port->buffers.tx, rx, port->rx_len);
                port->tx_len = port->rx_len;
                send_now(port);
            }
        }
        port->truncated = false;
        port->rx_len = 0;
    }
    if (use_ring && !port->rx_len && !port->busy) {
        arm_receive(port);
    }

    /* 不插进别人正在发的帧里, 错过的周期也不集中补发. */
    if (port->repeating && (int32_t)(now - port->due) >= 0) {
        port->due += port->period;
        if ((int32_t)(now - port->due) >= 0) {
            port->due = now + port->period;
        }
        if (port->busy || port->rx_len) {
            port->skipped++;
        } else {
            send_now(port);
            if (port->remaining && !--port->remaining) {
                port->repeating = false;
            }
        }
    }
}

static uint8_t command(port_t *port, unsigned cmd, const uint8_t *data, unsigned n,
                       uint8_t *out, unsigned *size)
{
    if (cmd == RS_SEND || cmd == RS_EVERY) {
        unsigned prefix = cmd == RS_EVERY ? 8 : 0;
        if (n <= prefix || n > CAP + prefix) {
            return INVALID;
        }
        if (!port->running || (port->config.flags & RX_ONLY) ||
            (prefix && (port->config.slave || (port->config.flags & ECHO)))) {
            return ORDER;
        }
        if (port->busy || port->repeating || port->rx_len) {
            return BUSY;
        }
        if (port->config.bits == 7) {
            for (unsigned i = prefix; i < n; i++) {
                if (data[i] & 0x80) {
                    return INVALID;
                }
            }
        }
        if (prefix) {
            uint32_t p;
            memcpy(&p, data, 4);
            if (!p || p > 86400000) {
                return INVALID;
            }
            port->period = p;
            memcpy(&port->remaining, data + 4, 4);
        }
        port->tx_len = n - prefix;
        memcpy(port->buffers.tx, data + prefix, port->tx_len);
        if (prefix) {
            port->repeating = true;
            port->due = ra_millis();
        } else {
            send_now(port);
        }
        return OK;
    }
    if (n) {
        return INVALID;
    }

    switch (cmd) {
    case RS_CLOSE:
        if (port->busy) {
            return BUSY;
        }
        if (port->running) {
            release(port);
        }
        return OK;

    case RS_CANCEL:
        port->repeating = false;
        return OK;

    case RS_STATUS: {
        /* 前 12 字节是启动参数, 后面的计数和标志固定各占 4 字节. */
        uint32_t s[] = {
            port->running,
            port->bus.actual_baud,
            port->received,
            port->sent,
            port->lost,
            port->bus.rx_error,
            port->bus.rx_overrun,
            port->busy,
            port->repeating,
            port->period,
            port->remaining,
            port->skipped,
            port->bad_crc,
        };
        memcpy(out, &port->config, sizeof(port->config));
        memcpy(out + sizeof(port->config), s, sizeof(s));
        *size += sizeof(port->config) + sizeof(s);
        return OK;
    }

    case RS_READ:
        if (port->used) {
            out[0] = get(port);
            out[1] = get(port);
            unsigned len = out[0] + ((out[1] & 1) << 8) + 6;
            for (unsigned i = 2; i < len; i++) {
                out[i] = get(port);
            }
            *size += len;
        }
        return OK;

    default:
        return INVALID;
    }
}

void rs485_poll(void)
{
    for (unsigned i = 0; i < PORT_COUNT; i++) {
        if (ports[i]) {
            poll_port(ports[i]);
        }
    }
}

static uint8_t inactive(unsigned cmd, unsigned n, uint8_t *out, unsigned *size)
{
    if (n) {
        return INVALID;
    }
    if (cmd == RS_STATUS) {
        memset(out, 0, 64);
        *size += 64;
        return OK;
    }
    return cmd == RS_READ || cmd == RS_CLOSE || cmd == RS_CANCEL ? OK : ORDER;
}

uint8_t rs485_command(unsigned cmd, const uint8_t *data, unsigned n, uint8_t *out, unsigned *size)
{
    if (cmd == SERIAL_LIST) {
        if (n) {
            return INVALID;
        }
        /* 每个 SCI 一个类型字节和原来的状态包. 查询不会消耗任何一路的实时记录. */
        for (unsigned i = 0; i < PORT_COUNT; i++) {
            port_t *port = ports[i];
            *out++ = !port ? 0 : port->ttl ? 1 : 2;
            (*size)++;
            if (port) {
                command(port, RS_STATUS, NULL, 0, out, size);
            } else {
                inactive(RS_STATUS, 0, out, size);
            }
            out += 64;
        }
        return OK;
    }

    int route = -1;
    if (cmd == TTL_SELECT) {
        if (n < 2 || data[0] >= TTL_ROUTE_COUNT || data[1] <= TTL_OPEN || data[1] > TTL_CANCEL) {
            return INVALID;
        }
        route = data[0];
        cmd = data[1];
        data += 2;
        n -= 2;
    }
    bool ttl = cmd >= TTL_OPEN;
    if (ttl) {
        cmd -= TTL_OPEN - RS_OPEN;
    }
    if (cmd == RS_OPEN) {
        settings_t c;
        if (n != sizeof(c)) {
            return INVALID;
        }
        memcpy(&c, data, sizeof(c));
        port_t **slot = entry(ttl ? pins_ttl_channel(c.route) : BOARD_RS485_SCI_CH);
        return slot ? start(slot, c, ttl) : INVALID;
    }

    port_t *port = NULL;
    if (!ttl) {
        port = find_port(BOARD_RS485_SCI_CH);
    } else if (route >= 0) {
        port = find_port(pins_ttl_channel(route));
    } else {
        /* 老命令只有一个 TTL 时自动选中. 多路时不能猜, 以免发错或误停. */
        for (unsigned i = 0; i < PORT_COUNT; i++) {
            if (ports[i] && ports[i]->ttl) {
                if (port) {
                    return BUSY;
                }
                port = ports[i];
            }
        }
    }
    if (!port || port->ttl != ttl || (route >= 0 && port->route != route)) {
        return inactive(cmd, n, out, size);
    }
    return command(port, cmd, data, n, out, size);
}
