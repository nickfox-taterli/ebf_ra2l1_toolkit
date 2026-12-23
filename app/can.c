#include "recorder.h"
#include "can.h"
#include "app_memory.h"
#include "board_config.h"
#include "protocol.h"
#include "ra_clock.h"
#include "ra_delay.h"
#include "ra_irq.h"
#include <string.h>

#define EXT 0x80000000u
#define RTR 0x40000000u
#define MATCH (1u << 29)
#define XID 0x1fffffffu
#define SID 0x7ffu
#define DEFAULT_DEPTH 256u
#define TX_NOW CAN_JOBS
#define FIFO_MB 28
#define CAN R_CAN0
#define TIMER R_GPT0

enum {
    NORMAL = 1,
    LISTEN,
};

enum {
    REQUEST = 0x80,
    SINGLE = 0x10,
    ABORTED = 4,
    SENT = 1,
};

enum {
    RESET = 1,
    HALT = 2,
    OPERATE = 0,
};

/* 0x22 的状态包保持 64 字节. 三个预留字段固定返回 0, 不挪动其它计数器. */
typedef struct {
    uint32_t rx;
    uint32_t tx;
    uint32_t failed;
    uint32_t missed;
    uint32_t overflow;
    uint32_t unread_lost;
    uint32_t reserved0;
    uint32_t filtered;
    uint32_t ms;
    uint32_t active;
    uint32_t pending;
    uint32_t bcr;
    uint32_t reserved1;
    uint32_t reserved2;
    uint32_t flags;
    uint32_t errors;
} stats_t;

_Static_assert(sizeof(stats_t) == 64, "CAN status size");

typedef struct {
    uint32_t due;
    uint32_t sent;
    uint32_t deadline;
    can_frame_t frame;
} slot_t;

static can_profile_t profile;
static volatile bool running;

static int rx_irq = -1;
static int remote_irq = -1;
static int tx_irq = -1;
static int tick_irq = -1;

static volatile stats_t stats;
static slot_t slots[CAN_JOBS + 1];

static uint16_t clocks_per_bit;
static uint64_t ticks;

/* 中断写 head, 上位机读 live. 只有 running 为真时中断才能碰这块内存. */
static can_record_t *ring;
static unsigned depth;
static volatile uint32_t head;
static volatile uint32_t live;

unsigned can_buffer_bytes(void)
{
    return ring ? depth * sizeof(*ring) : 0;
}

static bool valid_key(uint32_t key)
{
    return !(key & ~(EXT | RTR | ((key & EXT) ? XID : SID)));
}

static bool valid_frame(const can_frame_t *f)
{
    return valid_key(f->key) && f->dlc <= 8;
}

static bool valid_job(const can_job_t *j, unsigned mode)
{
    if (!j->period_ms && !j->match && !j->frame.dlc && !j->frame.key && !j->count && !j->step) {
        return true;
    }
    if (mode == LISTEN || !valid_frame(&j->frame)) {
        return false;
    }
    if (j->period_ms) {
        return j->period_ms <= 86400000u && !j->match &&
               j->step <= (j->frame.key & EXT ? XID : SID);
    }

    /* 应答用 match 的 bit29 标记启用, 这样 ID 0 也能触发. */
    return (j->match & MATCH) && valid_key(j->match & ~MATCH) && !j->step &&
           (j->match & ~MATCH) != j->frame.key;
}

/* TRM 27.4, 优先选 16 Tq, 采样点尽量靠近 87.5%. 不能整除的速率不凑数. */
static uint32_t timing(uint32_t bitrate)
{
    if (bitrate < 10000 || bitrate > 1000000 || BOARD_CAN_XTAL_HZ % bitrate) {
        return 0;
    }
    unsigned clocks = BOARD_CAN_XTAL_HZ / bitrate;
    static const uint8_t choices[] = {16, 20, 10, 8, 18, 15, 14, 13, 12, 11, 9};
    for (unsigned i = 0; i < sizeof(choices); i++) {
        unsigned tq = choices[i];
        if (clocks % tq) {
            continue;
        }
        unsigned t2 = tq >= 19 ? tq - 17 : 2;
        unsigned t1 = tq - 1 - t2;
        return ((t1 - 1) << 28) | ((clocks / tq - 1) << 16) | ((t2 - 1) << 8) | 1;
    }
    return 0;
}

static bool wait_mode(unsigned mode)
{
    CAN->CTLR_b.CANM = mode;
    for (unsigned n = 0; n < 200000; n++) {
        if ((CAN->STR & 0x700u) == mode << 8) {
            return true;
        }
    }
    return false;
}

static bool crystal(void)
{
    /* 主时钟仍然跑 HOCO, 只给 CAN 打开外部 8 MHz 晶振. */
    if (R_SYSTEM->MOSCCR) {
        R_SYSTEM->PRCR = 0xa501;
        R_SYSTEM->MOMCR = 0x08;
        R_SYSTEM->MOSCWTCR = 0x09;
        R_SYSTEM->MOSCCR = 0;
        R_SYSTEM->PRCR = 0xa500;
    }
    uint32_t start = ra_millis();
    while (!(R_SYSTEM->OSCSF & R_SYSTEM_OSCSF_MOSCSF_Msk)) {
        if (ra_timeout(start, 100)) {
            return false;
        }
    }
    return true;
}

/* 四个中断同优先级. 最快 1 Mbit/s 时 TSR 每 65.536 ms 回绕, GPT0 每 ms 来续一次. */
static uint64_t now_ticks(void)
{
    uint16_t raw = CAN->TSR;
    ticks += (uint16_t)(raw - (uint16_t)ticks);
    return ticks;
}

static void record(const can_frame_t *f, bool tx, uint64_t stamp)
{
    /* 队列满时优先保留最新帧. 上位机能从 LiveLost 看到被覆盖的条数. */
    if (head - live >= depth) {
        live++;
        stats.unread_lost++;
    }
    can_record_t *r = &ring[head & (depth - 1)];
    r->ticks = stamp;
    r->key = f->key;
    r->tx = tx;
    r->dlc = f->dlc;
    r->clocks_per_bit = clocks_per_bit;
    memcpy(r->data, f->data, 8);
    recorder_put(SOURCE_CAN, tx, r, sizeof(*r));
    __DMB();
    head++;
}

/* MB0 到 MB5 每个任务占一个, MB6 留给上位机立即发送.
 * 先填数据和软件状态, 最后写请求位, 否则中断可能读到上一次的帧. */
static bool submit(unsigned mb, const can_frame_t *f)
{
    if ((stats.pending & (1u << mb)) || CAN->MCTL_TX[mb] || CAN->STR_b.BOST) {
        return false;
    }
    uint32_t id = f->key & XID;
    CAN->MB[mb].ID = (f->key & (EXT | RTR)) | ((f->key & EXT) ? id : id << 18);
    CAN->MB[mb].DL = f->dlc;
    for (unsigned i = 0; i < 8; i++) {
        CAN->MB[mb].D[i] = f->data[i];
    }
    slots[mb].frame = *f;
    uint16_t timeout = profile.config.timeout_ms;
    slots[mb].deadline = stats.ms + (timeout ? timeout : 100);
    stats.pending |= 1u << mb;
    CAN->MCTL_TX[mb] = REQUEST | (timeout ? 0 : SINGLE);
    return true;
}

/* 只递增 ID 部分, 溢出时回到 0. 邮箱忙时这次不算完成, 下个周期沿用这个 ID. */
static void run_job(unsigned mb)
{
    const can_job_t *j = &profile.job[mb];
    can_frame_t f = j->frame;
    uint32_t mask = f.key & EXT ? XID : SID;
    f.key = (f.key & ~mask) | ((f.key + slots[mb].sent * j->step) & mask);
    if (!submit(mb, &f)) {
        stats.missed++;
        return;
    }
    slots[mb].sent++;
    if (j->count != 0 && slots[mb].sent == j->count) {
        stats.active &= ~(1u << mb);
    }
}

static void receive(unsigned index)
{
    volatile R_CAN0_MB_Type *mb = &CAN->MB[index];
    uint32_t id = mb->ID;
    can_frame_t f = {
        .key = (id & (EXT | RTR)) | ((id & EXT) ? id & XID : (id >> 18) & SID),
        .dlc = mb->DL_b.DLC,
    };
    if (f.dlc > 8) {
        f.dlc = 8;
    }
    if (!(id & RTR)) {
        for (unsigned i = 0; i < f.dlc; i++) {
            f.data[i] = mb->D[i];
        }
    }

    /* FIFO 前移后这个邮箱就可能变成下一帧, 时间戳也要在这里取走. */
    uint16_t raw = mb->TS;
    if (index == FIFO_MB) {
        CAN->RFPCR = 0xff;
    } else {
        CAN->MCTL_RX[index] = 0x40;
    }
    uint64_t now = now_ticks();
    stats.rx++;
    for (unsigned i = 0; i < CAN_JOBS; i++) {
        if ((stats.active & (1u << i)) && profile.job[i].match == (f.key | MATCH)) {
            run_job(i);
        }
    }

    /* 过滤只影响上位机看到的记录. 先匹配应答, 防止过滤掉触发帧.
     * 先算 16 位的相对间隔, 再从 64 位当前时间倒推, 这样跨回绕也能对上. */
    if ((f.key ^ profile.config.filter) & profile.config.mask) {
        stats.filtered++;
    } else {
        record(&f, false, now - (uint16_t)(now - raw));
    }
}

static void remote_rx(void *arg)
{
    (void)arg;
    ra_irq_clear(remote_irq);
    if (!running) {
        return;
    }
    for (unsigned i = 8; i <= 9; i++) {
        uint8_t status = CAN->MCTL_RX[i];
        if (status & R_CAN0_MCTL_RX_MSGLOST_Msk) {
            stats.overflow++;
        }
        if ((status & 3u) == 1) {
            receive(i);
        }
    }
}

static void receive_irq(void *arg)
{
    (void)arg;
    ra_irq_clear(rx_irq);
    if (!running) {
        return;
    }
    if (CAN->RFCR_b.RFMLF) {
        stats.overflow++;
        CAN->RFCR = 1;
    }
    while (!CAN->RFCR_b.RFEST) {
        receive(FIFO_MB);
    }
}

static void finish_tx(void)
{
    for (unsigned mb = 0; mb <= TX_NOW; mb++) {
        if (!(stats.pending & (1u << mb))) {
            continue;
        }
        uint8_t ctl = CAN->MCTL_TX[mb];
        if (!(ctl & (SENT | ABORTED))) {
            if ((int32_t)(stats.ms - slots[mb].deadline) >= 0) {
                CAN->MCTL_TX[mb] = SENT | ABORTED;
            }
            continue;
        }
        /* TRM 27.2.9, 先撤请求, 下一次写才清完成位. */
        CAN->MCTL_TX[mb] = SENT | ABORTED;
        CAN->MCTL_TX[mb] = 0;
        stats.pending &= ~(1u << mb);
        if (ctl & SENT) {
            stats.tx++;
            record(&slots[mb].frame, true, now_ticks());
        } else {
            stats.failed++;
        }
    }
}

static void transmit_irq(void *arg)
{
    (void)arg;
    ra_irq_clear(tx_irq);
    if (running) {
        finish_tx();
    }
}

static void timer_irq(void *arg)
{
    (void)arg;
    TIMER->GTST = 0;
    ra_irq_clear(tick_irq);
    if (!running) {
        return;
    }
    now_ticks();
    stats.ms++;

    /* 撤销和单次发送失败不一定有 TXM 中断. */
    if (stats.pending) {
        finish_tx();
    }
    for (unsigned i = 0; i < CAN_JOBS; i++) {
        uint32_t period = profile.job[i].period_ms;
        if ((stats.active & (1u << i)) && period && stats.ms == slots[i].due) {
            /* 按原定时刻排下一次. 本次就算抢不到邮箱也不把后面的周期推迟. */
            slots[i].due += period;
            run_job(i);
        }
    }
}

static void set_job(unsigned i, const can_job_t *j)
{
    profile.job[i] = *j;
    slots[i].due = stats.ms + 1;
    slots[i].sent = 0;
    if (j->period_ms || j->match) {
        stats.active |= 1u << i;
    } else {
        stats.active &= ~(1u << i);
    }
}

/* 一条记录占 24 字节. 每次应答最多返回 10 条, 只在复制单条时关中断. */
static unsigned take(uint8_t *out)
{
    unsigned count = 0;
    while (count < CAN_BATCH) {
        __disable_irq();
        if (live == head) {
            __enable_irq();
            break;
        }

        memcpy(out, &ring[live & (depth - 1)], sizeof(can_record_t));
        live++;
        __enable_irq();

        out += sizeof(can_record_t);
        count++;
    }

    return count * sizeof(can_record_t);
}

static void stop_controller(void)
{
    if (!running) {
        return;
    }
    running = false;
    TIMER->GTCR = 0;
    CAN->MIER = 0;
    /* 无 ACK 一直重发时也要能退出. */
    uint32_t last_stop = ra_millis();
    if (!wait_mode(RESET)) {
        CAN->CTLR_b.CANM = 3;
        while (!CAN->STR_b.RSTST) {
            if (ra_timeout(last_stop, 20)) {
                break;
            }
        }
    }
    stats.active = 0;
    stats.pending = 0;
}

static void release_ring(void)
{
    /* 控制器已经停了, 把未读记录一起清掉. 停止后再读就返回空批次. */
    live = head;
    app_buffer_free(ring);
    ring = NULL;
}

static bool configure(const can_config_t *c, uint32_t bcr)
{
    /* 同时给 CAN0 和 GPT0 开时钟. 先在复位模式下配位时序和接收邮箱. */
    ra_module_clock('B', 2, false);
    ra_module_clock('D', 5, false);
    CAN->CTLR_b.SLPM = 0;
    ra_delay_us(100);
    if (!wait_mode(RESET)) {
        return false;
    }
    CAN->CTLR = (RESET << 8) | 0x0d; /* FIFO, 混合 ID, 满了保留旧帧, 每位计一次. */
    CAN->BCR = bcr;
    CAN->MKR[6] = 0;
    CAN->MKR[7] = 0;
    CAN->FIDCR[0] = 0;
    CAN->FIDCR[1] = EXT;
    /* 两个 FIFO 比较器各收一种数据帧. 远程帧单独交给 MB8 和 MB9. */
    CAN->MKR[2] = 0;
    CAN->MB[8].ID = RTR;
    CAN->MB[9].ID = EXT | RTR;
    CAN->MKIVLR = 0;
    CAN->EIER = 0;
    if (CAN->BCR != bcr || !wait_mode(HALT)) {
        return false;
    }

    /* 进入 HALT 才能改 TCR. 只听时控制器不回 ACK, 正常收发时清零. */
    uint8_t test = c->mode == LISTEN ? 3 : 0;
    CAN->TCR = test;
    if (CAN->TCR != test) {
        return false;
    }
    CAN->MCTL_RX[8] = 0x40;
    CAN->MCTL_RX[9] = 0x40;

    if (remote_irq < 0) {
        remote_irq = ra_irq_attach(RA_EVT_CAN0_RXM, remote_rx, NULL, 1);
    }
    if (rx_irq < 0) {
        rx_irq = ra_irq_attach(RA_EVT_CAN0_RXF, receive_irq, NULL, 1);
    }
    if (tx_irq < 0) {
        tx_irq = ra_irq_attach(RA_EVT_CAN0_TXM, transmit_irq, NULL, 1);
    }
    if (tick_irq < 0) {
        tick_irq = ra_irq_attach(RA_EVT_GPT0_OVF, timer_irq, NULL, 1);
    }
    if (remote_irq < 0 || rx_irq < 0 || tx_irq < 0 || tick_irq < 0) {
        return false;
    }

    const ra_pin_cfg_t tx = {
        .pin = BOARD_CAN_TX_PIN,
        .psel = RA_PSEL_CAN,
        .dir_out = true,
        .level = true,
    };
    const ra_pin_cfg_t rx = {
        .pin = BOARD_CAN_RX_PIN,
        .psel = RA_PSEL_CAN,
    };
    if (ra_pin_cfg(&tx) != RA_OK || ra_pin_cfg(&rx) != RA_OK || !wait_mode(OPERATE)) {
        return false;
    }

    /* GPT0 只给任务排期和扩展计数, 帧到达时间由 CAN 控制器锁存. */
    TIMER->GTWP = 0xa500;
    TIMER->GTCR = 0;
    TIMER->GTUDDTYC = 1;
    TIMER->GTCNT = 0;
    TIMER->GTPR = RA_CLK_PCLKD_HZ / 1000 - 1;
    TIMER->GTST = 0;

    /* 启动时总是从空队列开始. 所有任务由当前上位机明确下发. */
    profile = (can_profile_t){.config = *c};
    ticks = 0;
    clocks_per_bit = BOARD_CAN_XTAL_HZ / c->bitrate;
    head = 0;
    live = 0;
    stats = (stats_t){.bcr = bcr};
    __DMB();
    running = true;
    CAN->MIER_FIFO = (1u << FIFO_MB) | (3u << 8) | ((1u << (TX_NOW + 1)) - 1);
    CAN->RFCR = 1;
    TIMER->GTCR = 1;
    return true;
}

uint8_t can_command(unsigned cmd, const uint8_t *data, unsigned n, uint8_t *out, unsigned *size)
{
    switch (cmd) {
    case CAN_OPEN: {
        can_config_t config;
        if (n != sizeof(config)) {
            return INVALID;
        }

        memcpy(&config, data, n);
        uint32_t bcr = timing(config.bitrate);
        unsigned requested = config.depth ? config.depth : DEFAULT_DEPTH;
        if (!bcr || (requested != 64 && requested != 128 && requested != DEFAULT_DEPTH) ||
            (config.mode != NORMAL && config.mode != LISTEN)) {
            return INVALID;
        }

        if (!crystal()) {
            return IO_ERROR;
        }

        /* 改速率直接复用原来的队列. 先拿到空间再开中断, 每帧都不用分配. */
        /* 换深度需要先停止, 内存不够时不打断正在运行的总线. */
        if (ring && depth != requested) {
            return BUSY;
        }
        if (!ring) {
            depth = requested;
            ring = app_buffer_alloc(depth * sizeof(*ring));
            if (!ring) {
                return BUSY;
            }
        }
        stop_controller();
        if (!configure(&config, bcr)) {
            release_ring();
            return IO_ERROR;
        }
        return OK;
    }

    case CAN_CLOSE:
        if (n) {
            return INVALID;
        }
        stop_controller();
        release_ring();
        return OK;

    case CAN_STATUS: {
        if (n) {
            return INVALID;
        }
        __disable_irq();
        stats_t s = stats;
        __enable_irq();
        s.flags = running;
        if (running) {
            s.errors = CAN->TECR | (CAN->RECR << 8) | (CAN->ECSR << 16) |
                       ((uint32_t)(CAN->STR & 0x1800u) << 13);
        }
        memcpy(out, &s, sizeof(s));
        *size += sizeof(s);
        return OK;
    }

    case CAN_READ:
        if (n) {
            return INVALID;
        }
        *size += take(out);
        return OK;

    case CAN_SEND: {
        can_frame_t f;
        if (n != sizeof(f)) {
            return INVALID;
        }
        memcpy(&f, data, n);
        if (!valid_frame(&f)) {
            return INVALID;
        }
        if (!running || profile.config.mode == LISTEN) {
            return ORDER;
        }
        __disable_irq();
        bool ok = submit(TX_NOW, &f);
        __enable_irq();
        return ok ? OK : BUSY;
    }

    case CAN_JOB: {
        can_job_t j;
        if (n != 1 + sizeof(j) || data[0] >= CAN_JOBS) {
            return INVALID;
        }
        if (!running) {
            return ORDER;
        }
        memcpy(&j, data + 1, sizeof(j));
        if (!valid_job(&j, profile.config.mode)) {
            return INVALID;
        }
        __disable_irq();
        /* 换任务或取消后, 旧帧不能一直等到总线恢复才发出去. */
        if (stats.pending & (1u << data[0])) {
            CAN->MCTL_TX[data[0]] = SENT | ABORTED;
        }
        set_job(data[0], &j);
        __enable_irq();
        return OK;
    }

    case CAN_CONFIG:
        if (n) {
            return INVALID;
        }
        memcpy(out, &profile, sizeof(profile));
        *size += sizeof(profile);
        return OK;

    default:
        return INVALID;
    }
}
