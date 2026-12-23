#include "timing.h"
#include "instruments.h"
#include "lab.h"
#include "pins.h"
#include "rules.h"
#include "recorder.h"
#include "protocol.h"
#include "app_memory.h"
#include "ra_delay.h"
#include "ra_dtc.h"
#include "ra_gpio.h"
#include "ra_clock.h"
#include <string.h>

/* GPT0 留给 CAN. GPT6 没有普通排针输出, 专门用它的溢出事件驱动采样. */
static R_GPT0_Type *const timers[] = {
    NULL, R_GPT1, R_GPT2, NULL, R_GPT4, R_GPT5, NULL, R_GPT7, R_GPT8,
};
typedef struct {
    uint8_t pin, timer, side;
} route_t;

static const route_t routes[] = {
    {0x14,1,1}, {0x15,1,0},
    {0x12,2,1}, {0x13,2,0}, {0x1d,2,0}, {0x1e,2,1}, {0x50,2,0},
    {0x1f,4,0}, {0x24,4,1}, {0x68,4,1},
    {0x10,5,1}, {0x11,5,0}, {0x48,5,1}, {0x49,5,0}, {0x69,5,0}, {0x6a,5,1},
    {0x33,7,1}, {0x34,7,0}, {0x63,7,0},
    {0x16,8,1}, {0x17,8,0},
};

static uint8_t active[9][2];
static uint8_t meter_timer;

unsigned timer_divider(unsigned hz, bool narrow, uint32_t *ticks)
{
    unsigned shift = 0;
    uint32_t clock = RA_CLK_PCLKD_HZ;
    while (narrow && clock / hz > 65535) {
        clock /= 4;
        shift++;
    }
    *ticks = (clock + hz / 2) / hz;
    return shift;
}

/* 同一 GPT 的 A/B 共享计数器, 比较值独立. 只重启本次涉及的 GPT,
 * 先把参数和引脚都验完, 避免配置到一半才发现某个脚不能用. */
typedef struct {
    unsigned ticks;
    unsigned scale;
    unsigned width[2];
    uint8_t pin[2];
    uint8_t changed;
} pwm_plan_t;

static const route_t *lookup(uint8_t pin)
{
    for (unsigned i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        if (routes[i].pin == pin) {
            return &routes[i];
        }
    }
    return NULL;
}

static uint8_t prepare_pwm(pwm_plan_t *plans, const uint8_t *p, unsigned n)
{
    if (n > 12 * 7 || n % 7) {
        return INVALID;
    }
    for (unsigned t = 0; t < 9; t++) {
        pwm_plan_t *a = plans + t;
        for (unsigned side = 0; side < 2; side++) {
            if (active[t][side]) {
                R_GPT0_Type *g = timers[t];
                a->pin[side] = active[t][side];
                a->ticks = g->GTPR + 1;
                a->scale = (g->GTCR >> 24) & 7;
                a->width[side] = g->GTCCR[side] + 1;
            }
        }
    }
    /* 先记下会被修改的输出. 允许一组同时换 A/B 的频率. */
    for (unsigned i = 0; i < n; i += 7) {
        const route_t *r = lookup(p[i]);
        if (!r) {
            return INVALID;
        }
        if (meter_timer == r->timer) {
            return BUSY;
        }
        pwm_plan_t *a = &plans[r->timer];
        if (a->changed & (1u << r->side)) {
            return INVALID;
        }
        if (a->pin[r->side] && a->pin[r->side] != r->pin) {
            return BUSY;
        }
        a->changed |= 1u << r->side;
        a->pin[r->side] = 0;
    }
    for (unsigned i = 0; i < n; i += 7) {
        const route_t *r = lookup(p[i]);
        pwm_plan_t *a = &plans[r->timer];
        uint32_t hz;
        memcpy(&hz, p + i + 1, 4);
        unsigned duty = p[i + 5] | (p[i + 6] << 8);
        if (!hz && !duty) {
            continue;
        }
        if (!hz || hz > 1000000 || !duty || duty >= 1000) {
            return INVALID;
        }
        uint32_t ticks;
        unsigned scale = timer_divider(hz, r->timer >= 4, &ticks);
        unsigned high = ((uint64_t)ticks * duty + 500) / 1000;
        if (!high || high >= ticks) {
            return INVALID;
        }
        if (a->pin[1-r->side] && (a->ticks != ticks || a->scale != scale)) {
            return BUSY;
        }
        a->ticks = ticks;
        a->scale = scale;
        a->width[r->side] = high;
        a->pin[r->side] = r->pin;
    }
    return OK;
}

static uint8_t apply_pwm(pwm_plan_t *plans)
{
    uint8_t held[12];
    unsigned count = 0;
    for (unsigned t = 0; t < 9; t++) {
        for (unsigned side = 0; side < 2; side++) {
            uint8_t pin = plans[t].pin[side];
            if (pin && !active[t][side]) {
                if (!pins_take(pin, PIN_PWM)) {
                    while (count) {
                        pins_give(held[--count], PIN_PWM);
                    }
                    return BUSY;
                }
                held[count++] = pin;
            }
        }
    }
    unsigned start = 0;
    R_GPT0_Type *shared = NULL;
    for (unsigned t = 0; t < 9; t++) {
        pwm_plan_t *a = plans + t;
        if (!a->changed) {
            continue;
        }
        R_GPT0_Type *g = timers[t];
        ra_module_clock('D', t >= 4 ? 6 : 5, false);
        g->GTWP = 0xa500;
        g->GTCR = 0;
        g->GTIOR = 0;
        g->GTUDDTYC = 1;
        g->GTCNT = 0;
        g->GTSSR = R_GPT0_GTSSR_CSTRT_Msk;
        uint32_t ctrl = 0;
        for (unsigned side = 0; side < 2; side++) {
            uint8_t pin = a->pin[side];
            if (pin) {
                g->GTCCR[side] = a->width[side] - 1;
                ctrl |= 0x119u << (16 * side);
                ra_pin_cfg(&(ra_pin_cfg_t){.pin = pin, .psel = RA_PSEL_GPT, .dir_out = true});
            } else if (active[t][side]) {
                pins_give(active[t][side], PIN_PWM);
            }
            active[t][side] = pin;
        }
        if (ctrl) {
            g->GTPR = a->ticks - 1;
            g->GTIOR = ctrl;
            g->GTCR = a->scale << 24;
            start |= 1u << t;
            shared = g;
        }
    }
    /* TRM 20.3.8.1, 一次写共享 GTSTR, 各计数器从零同步出发. */
    if (shared) {
        shared->GTSTR = start;
    }
    return OK;
}

static uint8_t pwm(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    if (n) {
        pwm_plan_t plans[9] = {0};
        uint8_t err = prepare_pwm(plans, p, n);
        if (err || (err = apply_pwm(plans)) != OK) {
            return err;
        }
    }
    for (unsigned t = 0; t < 9; t++) {
        for (unsigned side = 0; side < 2; side++) {
            if (!active[t][side]) {
                continue;
            }
            R_GPT0_Type *g = timers[t];
            uint32_t ticks = g->GTPR + 1;
            uint32_t clock = RA_CLK_PCLKD_HZ >> (2 * ((g->GTCR >> 24) & 7));
            unsigned duty = ((uint64_t)(g->GTCCR[side] + 1) * 1000 + ticks / 2) / ticks;
            uint32_t rate = (clock + ticks / 2) / ticks;
            out[0] = active[t][side];
            out[1] = t;
            memcpy(out + 2, &rate, 4);
            out[6] = duty;
            out[7] = duty >> 8;
            out += 8;
            *size += 8;
        }
    }
    return OK;
}

typedef struct {
    ra_dtc_info_t info[2];
    int irq;
    uint32_t deadline;
    uint16_t count;
    uint16_t mask;
    uint8_t drive;
    uint8_t lanes;
    bool recording;
    bool stream;
    uint16_t samples[];
} capture_t;

/* 81 扩展抓取. 采样时每路连续放, 采完才从后向前分成发送页.
 * 一页 700 个半字, 头尾一共留 16 B, 不用再常驻第二份大应答. */
enum { PAGE_POINTS = 700, PAGE_PADDING = 16, TRACE_TIMEOUT = 6 };
typedef struct {
    uint8_t mode, lane;
    uint16_t mask, value, pre, timeout;
    uint16_t length, stride, block, previous, start;
    uint32_t seen, until, limit;
    volatile uint8_t state;
    bool packed;
} trace_t;
static trace_t *trace;
enum { WAITING, READY, TIMED_OUT };

static unsigned half(const uint8_t *p)
{
    return p[0] | (p[1] << 8);
}

static capture_t *capture;
static uint32_t ticket;
#define CLOCK R_GPT6

/* 到 5 kS/s 用四块轮换, 擦扇区期间仍由 DTC 继续收. 更高频率
 * 先在 RAM 抓完整段再落盘, 写 Flash 的耗时不挤占采样时间. */
static uint8_t inputs[4];
static uint8_t saved_inputs[4];
static uint8_t last_lanes;

/* 单路沿用原记录. 多路给 4 个引脚号留 4 B, 每块只收完整扫描组. */
static unsigned frames(unsigned lanes)
{
    return lanes == 1 ? ADC_BLOCK_POINTS : (ADC_BLOCK_POINTS - 2) / lanes;
}

/* 固定描述符有两个位置. 超过两路时在采样区尾部单独放整条链. */
static ra_dtc_info_t *descriptors(capture_t *c)
{
    if (c->lanes <= 2) {
        return c->info;
    }
    return (ra_dtc_info_t *)(void *)(c->samples + (((trace ? trace->stride * c->lanes : c->count) + 1) & ~1u));
}

static unsigned extra_info(unsigned lanes)
{
    return lanes > 2 ? lanes * sizeof(ra_dtc_info_t) : 0;
}
typedef struct {
    uint32_t running, hz, target;
    volatile uint32_t received;
    volatile uint32_t saved;
    volatile uint32_t error;
    uint32_t pin, reference;
} sample_stats_t;

static sample_stats_t adc, logic;
static uint8_t logic_pins[16];
static unsigned logic_lanes;
/* DTC 只管四段原始半字. 数字采样要攒够一页才写 Flash,
 * 所以环里可以复用到 drained, 安全落盘的位置另看 saved. */
static volatile uint32_t drained;

static unsigned group_size(const capture_t *c)
{
    return c->lanes ? frames(c->lanes) : c->count / 4;
}

static logic_block_t *logic_page(capture_t *c)
{
    return (logic_block_t *)(void *)(c->samples + c->count);
}

static bool flush_samples(bool stop);

unsigned sample_log_bytes(void)
{
    return (adc.running || logic.running) ? sizeof(capture_t) + ((capture->count * 2u + 3) & ~3u) +
                         extra_info(capture->lanes) + (logic.running ? sizeof(logic_block_t) : 0) : 0;
}

bool timing_adc_busy(void)
{
    return capture && capture->lanes && capture->irq >= 0;
}

/* 先接好下一块 DTC, 再检查刚完成的块. 多留两块, 触发在块尾或
 * 跨过缓冲区末尾时都能保存触发前的那段历史. */
static __attribute__((noinline)) void scan_block(capture_t *c, trace_t *t, unsigned start, unsigned next)
{
    t->start = next;
    const uint16_t *row = c->samples + t->lane * t->stride + start;
    for (unsigned i = 0; !t->until && i < t->block; i++) {
        unsigned index = t->seen + i;
        if (index >= t->limit) {
            CLOCK->GTCR = 0;
            t->state = TIMED_OUT;
            return;
        }
        unsigned v = row[i] & t->mask;
        bool hit;
        switch (t->mode) {
        case 1: hit = index && t->previous < t->value && v >= t->value; break;
        case 2: hit = index && t->previous >= t->value && v < t->value; break;
        case 3: hit = v >= t->value; break;
        case 4: hit = v < t->value; break;
        default: hit = v == t->value; break;
        }
        t->previous = v;
        if (hit && index >= t->pre) {
            t->until = index - t->pre + t->length;
        }
    }
    t->seen += t->block;
    if (t->until && t->seen >= t->until) {
        CLOCK->GTCR = 0;
        t->state = READY;
    }
}

static void trigger_block(void *ctx)
{
    capture_t *c = ctx;
    trace_t *t = trace;
    if (t->state != WAITING) {
        ra_irq_clear(c->irq);
        return;
    }
    /* 连续采样时不关 NVIC. 上一块尾部留下的挂起中断不能重装正在搬的块. */
    unsigned irq = c->irq;
    unsigned event = R_ICU->IELSR[irq];
    if (event & (1u << 24)) {
        return;
    }
    R_ICU->IELSR[irq] = event & 31u;
    unsigned start = t->start;
    unsigned next = start + t->block == t->stride ? 0 : start + t->block;
    /* 触发采集限制为 100 kS/s, 给块边界的重装和其它中断留时间. */
    if (c->lanes <= 1) {
        c->info[0].dst = c->samples + next;
        c->info[0].cra = t->block;
    } else {
        ra_dtc_info_t *d = descriptors(c);
        for (unsigned i = 0; i < c->lanes; i++) {
            d[i].dst = c->samples + i * t->stride + next;
            d[i].cra = t->block;
        }
    }
    __DMB();
    R_ICU->IELSR[irq] = (event & 31u) | (1u << 24);
    scan_block(c, t, start, next);
}

static void done(void *ctx)
{
    capture_t *c = ctx;
    ra_irq_clear(c->irq);
    if (trace) {
        CLOCK->GTCR = 0;
        trace->state = READY;
        return;
    }
    if (c->recording) {
        sample_stats_t *log = c->lanes ? &adc : &logic;
        unsigned group = group_size(c);
        unsigned received = log->received;
        unsigned remaining = log->target - received;
        received += remaining < group || !c->stream ? remaining : group;
        log->received = received;
        if (received < log->target) {
            /* 主任务没来得及落盘时停在边界, 不覆盖还没写的样本. */
            if (received - drained >= 4 * group) {
                log->error = BUSY;
            } else {
                remaining = log->target - received;
                ra_dtc_info_t *d = descriptors(c);
                for (unsigned i = 0; i < (c->lanes ? c->lanes : 1); i++) {
                    d[i].dst = c->samples + i * 4 * group + received % (4 * group);
                    d[i].cra = remaining < group ? remaining : group;
                }
                if (ra_dtc_enable(c->irq) == RA_OK) {
                    return;
                }
                log->error = IO_ERROR;
            }
        }
    }
    CLOCK->GTCR = 0;
}

static void finish(capture_t *c)
{
    if (c->irq >= 0) {
        CLOCK->GTCR = 0;
        if (c->lanes) {
            R_ELC->ELSR[8].HA = 0;
            R_ADC0->ADCSR = 0;
            R_ADC0->ADSTRGR = 0x3f3f;
            for (unsigned i = 0; i < c->lanes; i++) {
                pins_give(inputs[i], PIN_BUS);
            }
        }
        ra_irq_detach(c->irq);
        c->irq = -1;
        pins_give(c->drive, PIN_SCOPE);
    }
}

static void drop(void)
{
    finish(capture);
    app_buffer_free(capture);
    capture = NULL;
    trace = NULL;
}

void timing_poll(void)
{
    if (!capture) {
        return;
    }
    if (capture->recording) {
        flush_samples(false);
        return;
    }
    if ((int32_t)(ra_millis() - capture->deadline) >= 0) {
        drop();
    } else if (trace ? trace->state != WAITING : !ra_dtc_remaining(descriptors(capture))) {
        finish(capture);
    }
}

static R_PORT0_Type *port(unsigned i)
{
    return (R_PORT0_Type *)(R_PORT0_BASE + i * (R_PORT1_BASE - R_PORT0_BASE));
}

/* 一次采一个 PORT 的低 16 位, 只导出排针表中的脚. 可选第二级 DTC
 * 同步送下一位到另一脚的置位/清零寄存器, 不会改到同组其他输出.
 * 第一个样本是启动前电平, 第 i 位在第 i+1 个样本里看到. */
static uint8_t acquire(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size, sample_stats_t *log)
{
    const uint8_t *trigger = NULL;
    if (p[0] == 0x81 && !log) {
        if (n < 19) {
            return INVALID;
        }
        trigger = p + 1;
        p += 11;
        n -= 11;
    }
    unsigned bank = p[0], drive = p[1], count = p[2] | (p[3] << 8);
    uint32_t hz;
    memcpy(&hz, p + 4, 4);
    /* 0x80 选择模拟输入, 第二字节改为 ADC 脚. 和逻辑采集共用内存及取数票据. */
    bool analog = bank == 0x80;
    unsigned lanes = analog ? n - 7 : 1;
    bool play = !analog && drive != 255;
    if ((!analog && bank >= 10) || count < 2 || lanes > 4 || count * lanes > 2048 || hz < (log ? 1u : 100u) ||
        hz > (analog ? 100000u / lanes : 200000u) ||
        (!analog && n != 8 + (play ? (count + 7) / 8 : 0))) {
        return INVALID;
    }
    uint16_t mask = analog ? 0xfff : 0;
    for (unsigned i = 0; !analog && i < 16; i++) {
        if (pins_index(RA_PIN(bank, i)) >= 0) {
            mask |= 1u << i;
        }
    }
    if (!mask) {
        return INVALID;
    }
    if (capture || (analog && rule_uses_adc())) {
        return BUSY;
    }
    trace_t plan = {0};
    unsigned stride = count;
    unsigned room = log && !analog ? sizeof(logic_block_t) : 0;
    if (trigger) {
        plan.mode = trigger[0];
        plan.lane = trigger[1];
        plan.mask = half(trigger + 2);
        plan.value = half(trigger + 4);
        plan.pre = half(trigger + 6);
        plan.timeout = half(trigger + 8);
        plan.length = count;
        if (plan.mode) {
            if (hz > 100000 || play || plan.mode > 5 || plan.lane >= lanes || !plan.mask ||
                (plan.mask & ~mask) || (plan.value & ~plan.mask) ||
                (analog && (plan.mode == 5 || plan.mask != 4095)) ||
                plan.pre >= count || !plan.timeout || plan.timeout > 10000) {
                return INVALID;
            }
            unsigned block = hz / 500u + 1;
            if (block > 32 / lanes) {
                block = 32 / lanes;
            }
            plan.block = block;
            stride = ((count + block - 1) / block + 2) * block;
            plan.limit = plan.pre + (hz * plan.timeout + 999u) / 1000u;
        }
        plan.stride = stride;
        room = sizeof(plan) + PAGE_PADDING * ((count * lanes + PAGE_POINTS - 1) / PAGE_POINTS);
    }
    unsigned extra = (stride * lanes * 2 + 3) & ~3u;
    unsigned bytes = sizeof(capture_t) + extra + extra_info(lanes) + (play ? count * 4 : 0) + room;
    capture_t *c = app_buffer_alloc(bytes);
    if (!c) {
        return BUSY;
    }
    if (play && !pins_take(drive, PIN_SCOPE)) {
        app_buffer_free(c);
        return BUSY;
    }
    unsigned channels[4] = {0};
    if (analog) {
        uint32_t select = 0;
        for (unsigned i = 0; i < lanes; i++) {
            inputs[i] = i ? p[7 + i] : drive;
            uint8_t err = lab_adc_select(inputs[i], &channels[i]);
            if (err || (select & (1u << channels[i]))) {
                while (i) {
                    pins_give(inputs[--i], PIN_BUS);
                }
                app_buffer_free(c);
                return err ? err : INVALID;
            }
            select |= 1u << channels[i];
        }
        /* 每次触发硬件按通道号顺序扫完, ADI 只来一次. DTC 按请求顺序
         * 把 ADDRn 分到各自的连续缓冲, 保持各通道同一采样索引. */
        R_ADC0->ADANSA[0] = select;
        R_ADC0->ADANSA[1] = select >> 16;
    }
    capture = c;
    if (trigger) {
        trace = (trace_t *)((uint8_t *)c + bytes - sizeof(plan));
        *trace = plan;
    }
    c->lanes = analog ? lanes : 0;
    c->recording = log != NULL;
    c->stream = log && hz * lanes <= 5000;
    c->count = count * lanes;
    c->mask = mask;
    c->drive = drive;
    c->irq = ra_irq_attach(analog ? RA_EVT_ADC120_ADI : RA_EVT_GPT6_OVF,
                           plan.mode ? trigger_block : done, c, plan.mode ? 0 : 2);
    if (c->irq < 0) {
        for (unsigned i = 0; i < c->lanes; i++) {
            pins_give(inputs[i], PIN_BUS);
        }
        pins_give(drive, PIN_SCOPE);
        drop();
        return BUSY;
    }
    ra_module_clock('D', 6, false);
    CLOCK->GTWP = 0xa500;
    CLOCK->GTCR = 0;
    CLOCK->GTUDDTYC = 1;
    CLOCK->GTCNT = 0;
    CLOCK->GTST = 0;
    uint32_t ticks;
    unsigned scale = timer_divider(hz, true, &ticks);
    CLOCK->GTPR = ticks - 1;

    ra_dtc_xfer_t x[4] = {{
        .size = RA_DTC_SIZE_HALFWORD, .count = count,
        /* TRM 17.2.2, 半字访问 PIDR 用偏移 6, 偏移 4 是 EIDR. */
        .src = analog ? (const void *)&R_ADC0->ADDR[channels[0]] : (const uint8_t *)port(bank) + 6,
        .dst = c->samples, .dst_addr = RA_DTC_ADDR_INC, .chain_next = play,
    }};
    if (play) {
        uint32_t *words = (void *)((uint8_t *)c->samples + extra);
        for (unsigned i = 0; i < count; i++) {
            bool high = p[8 + i / 8] & (1u << (i & 7));
            words[i] = 1u << (RA_PIN_BIT(drive) + (high ? 0 : 16));
        }
        ra_pin_cfg(&(ra_pin_cfg_t){.pin = drive, .dir_out = true});
        x[1] = (ra_dtc_xfer_t){
            .size = RA_DTC_SIZE_WORD, .count = count,
            .src = words, .src_addr = RA_DTC_ADDR_INC,
            .dst = (void *)&port(RA_PIN_PORT(drive))->PCNTR3,
        };
    }
    if (analog) {
        unsigned length = c->stream ? frames(lanes) : count;
        if (log && length > log->target) {
            length = log->target;
        }
        for (unsigned i = 0; i < lanes; i++) {
            x[i] = (ra_dtc_xfer_t){
                .size = RA_DTC_SIZE_HALFWORD, .count = length,
                .src = (const void *)&R_ADC0->ADDR[channels[i]],
                .dst = c->samples + i * count, .dst_addr = RA_DTC_ADDR_INC,
                .chain_next = i + 1 < lanes,
            };
        }
    }
    if (log && !analog) {
        unsigned group = group_size(c);
        x[0].count = log->target < group ? log->target : group;
    }
    if (plan.mode) {
        for (unsigned i = 0; i < lanes; i++) {
            x[i].count = plan.block;
            x[i].dst = c->samples + i * stride;
        }
    }
    if (ra_dtc_setup(c->irq, descriptors(c), x, play ? 2 : lanes) != RA_OK ||
        ra_dtc_enable(c->irq) != RA_OK) {
        drop();
        return IO_ERROR;
    }
    if (analog) {
        /* TRM 表 30.22. GPT6 溢出走 ELC_AD00 启动一次转换,
         * 转换结束才让 DTC 取数. 网络传输不参与定时. */
        ra_module_clock('C', 14, false);
        R_ELC->ELSR[8].HA = 0x6e;
        R_ELC->ELCR = 0x80;
        R_ADC0->ADSTRGR = 0x093f;
        R_ADC0->ADCSR = R_ADC0_ADCSR_ADIE_Msk | R_ADC0_ADCSR_TRGE_Msk;
    }
    uint32_t clock = RA_CLK_PCLKD_HZ >> (2 * scale);
    hz = (clock + ticks / 2) / ticks;
    c->deadline = ra_millis() + count * 1000u / hz + plan.timeout + 15000;
    if (log) {
        drained = 0;
        log->hz = hz;
        if (analog) {
            last_lanes = lanes;
            memcpy(saved_inputs, inputs, lanes);
            adc = *log;
        } else {
            logic = *log;
            memset(logic_page(c), 0, sizeof(logic_block_t));
        }
        CLOCK->GTCR = (scale << 24) | 1;
        return OK;
    }
    CLOCK->GTCR = (scale << 24) | 1;
    ticket++;
    memcpy(out, &ticket, 4);
    memcpy(out + 4, &hz, 4);
    *size += 8;
    return OK;
}

static void reverse_samples(uint16_t *row, unsigned n)
{
    for (unsigned i = 0; i < n / 2; i++) {
        uint16_t tmp = row[i];
        row[i] = row[n - 1 - i];
        row[n - 1 - i] = tmp;
    }
}

static void pack_trace(capture_t *c, trace_t *t)
{
    /* 环形区原地旋转, 然后去掉块末多采的点. 只导出引脚表内的位. */
    if (t->mode) {
        unsigned start = (t->until - t->length) % t->stride;
        for (unsigned i = 0; i < (c->lanes ? c->lanes : 1); i++) {
            uint16_t *row = c->samples + i * t->stride;
            if (start) {
                reverse_samples(row, start);
                reverse_samples(row + start, t->stride - start);
                reverse_samples(row, t->stride);
            }
            memmove(c->samples + i * t->length, row, 2 * t->length);
        }
    }
    for (unsigned i = 0; i < c->count; i++) {
        c->samples[i] &= c->mask;
    }
    for (unsigned end = c->count; end; ) {
        unsigned page = (end - 1) / PAGE_POINTS;
        unsigned pos = page * PAGE_POINTS;
        uint8_t *dst = (uint8_t *)(c->samples + pos) + page * PAGE_PADDING;
        memmove(dst + FRAME_HEADER + 1, c->samples + pos, (end - pos) * 2);
        end = pos;
    }
    t->packed = true;
}

/* 仅供不经过 2A 缓存的只读请求. 同一页可以重取, 直到持票人显式释放. */
uint8_t trace_page(const uint8_t *p, unsigned n, uint8_t **frame, unsigned *size)
{
    if (n != 6 || !capture || !trace || memcmp(p, &ticket, 4)) {
        return ORDER;
    }
    unsigned pos = half(p + 4);
    if (pos >= capture->count || pos % PAGE_POINTS) {
        return INVALID;
    }
    if (trace->state == WAITING) {
        return OK;
    }
    finish(capture);
    if (trace->state != READY) {
        return trace->state == TIMED_OUT ? TRACE_TIMEOUT : IO_ERROR;
    }
    if (!trace->packed) {
        pack_trace(capture, trace);
    }
    unsigned count = capture->count - pos;
    *frame = (uint8_t *)(capture->samples + pos) + (pos / PAGE_POINTS) * PAGE_PADDING;
    *size += 2 * (count < PAGE_POINTS ? count : PAGE_POINTS);
    return OK;
}

uint8_t timing_command(unsigned cmd, const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    if (cmd == LAB_PWM) {
        return pwm(p, n, out, size);
    }
    if (n >= 8) {
        return acquire(p, n, out, size, NULL);
    }
    if ((n != 4 && n != 6) || !capture || capture->recording || memcmp(p, &ticket, 4)) {
        return ORDER;
    }
    if (n == 4) {
        drop();
        return OK;
    }
    if (trace) {
        return ORDER;
    }
    unsigned offset = p[4] | (p[5] << 8);
    if (offset >= capture->count) {
        return INVALID;
    }
    if (ra_dtc_remaining(descriptors(capture))) {
        return OK;
    }
    finish(capture);
    for (unsigned k = offset; k < capture->count && k - offset < 128; k++) {
        uint16_t v = capture->samples[k] & capture->mask;
        memcpy(out, &v, 2);
        out += 2;
        *size += 2;
    }
    return OK;
}

/* 位流按时刻优先, 再按用户选的脚排序. 只复制选中的位,
 * 不会把同组其它功能的电平写入记录. */
static bool commit_logic(logic_block_t *page)
{
    if (!page->count) {
        return true;
    }
    if (!recorder_logic_write(page)) {
        return false;
    }
    logic.saved += page->count;
    page->offset = logic.saved;
    page->count = 0;
    memset(page->bits, 0, sizeof(page->bits));
    return true;
}

static bool pack_logic(logic_block_t *page, const uint16_t *src, unsigned count)
{
    for (unsigned i = 0; i < count; i++) {
        unsigned bit = page->count * logic_lanes;
        for (unsigned k = 0; k < logic_lanes; k++, bit++) {
            if (src[i] & (1u << (logic_pins[k] & 15))) {
                page->bits[bit / 8] |= 1u << (bit % 8);
            }
        }
        page->count++;
        if (page->count == logic.reference && !commit_logic(page)) {
            return false;
        }
    }
    return true;
}

static unsigned partial_count(capture_t *c, const sample_stats_t *log)
{
    unsigned left = log->target - log->received;
    if (!left || log->error) {
        return 0;
    }
    unsigned group = group_size(c);
    unsigned chunk = left < group || !c->stream ? left : group;
    return chunk - ra_dtc_remaining(descriptors(c));
}

/* 平时每圈消费一段. 手动停止时先关触发, 正在填的半段也要带走. */
static bool flush_samples(bool stop)
{
    capture_t *c = capture;
    sample_stats_t *log = c->lanes ? &adc : &logic;
    unsigned group = group_size(c);
    if (stop && c->irq >= 0) {
        CLOCK->GTCR = 0;
        ra_delay_us(10);
        finish(c);
        log->received += partial_count(c, log);
    }
    while (drained < log->received) {
        unsigned count = log->received - drained;
        if (count > group) {
            count = group;
        }
        unsigned off = c->stream ? drained % (4 * group) : drained;
        if (!c->lanes) {
            if (!pack_logic(logic_page(c), c->samples + off, count)) {
                log->error = IO_ERROR;
                break;
            }
        } else {
            if (!recorder_adc_write(inputs, c->lanes, log->reference, log->hz, drained,
                                    c->samples + off, c->count / c->lanes, count)) {
                log->error = IO_ERROR;
                break;
            }
            log->saved += count;
        }
        drained += count;
        if (!stop && drained < log->received) {
            return true;
        }
    }
    if (stop || log->error || drained == log->target) {
        finish(c);
        if (!c->lanes && log->error != IO_ERROR && !commit_logic(logic_page(c))) {
            log->error = IO_ERROR;
        }
        log->running = 0;
        drop();
        recorder_sample_end(log->error != 0);
    }
    return !log->error;
}

bool sample_log_stop(void)
{
    return (!adc.running && !logic.running) || flush_samples(true);
}

/* 6E: Hz u32, 点数 u32, 每块最多几组 u16, 后面是同一 PORT 的引脚.
 * 0 点表示用完剩余整块. 不改变 PFS, 因此也能旁观已在工作的输出. */
uint8_t logic_log_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size, unsigned blocks)
{
    if (n == 1 && !p[0]) {
        if (logic.running) {
            flush_samples(true);
        }
    } else if (n) {
        if (n < 11 || n > 26) {
            return INVALID;
        }
        unsigned lanes = n - 10;
        unsigned bank = p[10] >> 4;
        unsigned mask = 0;
        for (unsigned i = 10; i < n; i++) {
            unsigned bit = 1u << (p[i] & 15);
            if (pins_index(p[i]) < 0 || p[i] >> 4 != bank || (mask & bit)) {
                return INVALID;
            }
            mask |= bit;
        }
        unsigned max_points = 464 * 8 / lanes;
        unsigned per = half(p + 8);
        if (!per) {
            per = max_points;
        }
        sample_stats_t log = {.running = 1, .pin = bank, .reference = per};
        memcpy(&log.hz, p, 4);
        memcpy(&log.target, p + 4, 4);
        if (!log.target) {
            log.target = blocks * per;
        }
        if (!log.hz || log.hz > 5000 || per > max_points ||
            (per < ADC_BLOCK_POINTS && per < log.hz && per != max_points) ||
            !log.target || log.target > blocks * per) {
            return INVALID;
        }
        unsigned count = 4 * (per < ADC_BLOCK_POINTS ? per : ADC_BLOCK_POINTS);
        uint8_t request[8] = {bank, 255, count, count >> 8, p[0], p[1], p[2], p[3]};
        uint8_t err = acquire(request, sizeof(request), NULL, NULL, &log);
        if (err) {
            return err;
        }
        logic_lanes = lanes;
        memcpy(logic_pins, p + 10, lanes);
        logic_block_t *page = logic_page(capture);
        page->bank = bank;
        page->lanes = lanes;
        page->hz = logic.hz;
        for (unsigned i = 0; i < lanes; i++) {
            page->order[i / 2] |= (logic_pins[i] & 15u) << (4 * (i % 2));
        }
    }
    /* 低速时可能数分钟才填满一段. 进度带上当前 DTC 段, 不提前算作落盘. */
    __disable_irq();
    sample_stats_t snapshot = logic;
    if (logic.running) {
        snapshot.received += partial_count(capture, &logic);
    }
    __enable_irq();
    memcpy(out, &snapshot, sizeof(snapshot));
    memcpy(out + sizeof(snapshot), logic_pins, logic_lanes);
    *size += sizeof(snapshot) + logic_lanes;
    return OK;
}

uint8_t adc_log_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size, unsigned available)
{
    if (n == 1 && !p[0]) {
        if (adc.running) {
            flush_samples(true);
        }
    } else if (n) {
        if (n < 11 || n > 14) {
            return INVALID;
        }
        unsigned lanes = n - 10;
        available = available / ADC_BLOCK_POINTS * frames(lanes);
        sample_stats_t log = {.running = 1, .pin = p[0], .reference = p[9] | (p[10] << 8)};
        memcpy(&log.hz, p + 1, 4);
        memcpy(&log.target, p + 5, 4);
        if (!log.target) {
            log.target = available;
        }
        if (!log.hz || log.hz > 100000 / lanes || log.reference < 1800 || log.reference > 5500 ||
            log.target < 2 || log.target > available || (log.hz * lanes > 5000 && log.target * lanes > 2048)) {
            return INVALID;
        }
        unsigned count = log.hz * lanes > 5000 ? log.target : 4 * frames(lanes);
        uint8_t request[11] = {0x80, p[0], count, count >> 8, p[1], p[2], p[3], p[4]};
        memcpy(request + 8, p + 11, lanes - 1);
        uint8_t err = acquire(request, 7 + lanes, NULL, NULL, &log);
        if (err) {
            return err;
        }
    }
    memcpy(out, &adc, sizeof(adc));
    *size += sizeof(adc);
    if (last_lanes > 1) {
        memcpy(out + sizeof(adc), saved_inputs, last_lanes);
        *size += last_lanes;
    }
    return OK;
}

/* GPT3 一直空着, 用它的溢出事件做数字时序. 一次写 PCNTR3 只
 * 改动已借到的位, 同组的其它 GPIO 和串口完全不受影响. */
typedef struct {
    ra_dtc_info_t info;
    int irq;
    uint32_t hz;
    uint16_t count, mask;
    uint8_t bank, loop;
    volatile bool running;
    uint32_t words[];
} pattern_t;
static pattern_t *pattern;

static void pattern_end(void *ctx)
{
    pattern_t *s = ctx;
    R_GPT3->GTCR = 0;
    s->running = false;
    ra_irq_clear(s->irq);
}

static void drop_pattern(pattern_t *s)
{
    if (s->irq >= 0) {
        R_GPT3->GTCR = 0;
        ra_irq_detach(s->irq);
    }
    for (unsigned i = 0; i < 16; i++) {
        if (s->mask & (1u << i)) {
            pins_give(RA_PIN(s->bank, i), PIN_SCOPE);
        }
    }
    app_buffer_free(s);
    pattern = NULL;
}

static uint8_t start_pattern(const uint8_t *p, unsigned n)
{
    if (n < 10 || (n & 1) || p[0] < 1 || p[0] > 2 || p[1] > 9) {
        return INVALID;
    }
    unsigned count = (n - 8) / 2;
    uint16_t mask = p[2] | (p[3] << 8);
    uint32_t hz;
    memcpy(&hz, p + 4, 4);
    if (!mask || !hz || hz > 200000 || count > (p[0] == 2 ? 256u : 1000u)) {
        return INVALID;
    }
    if (pattern) {
        return BUSY;
    }
    pattern_t *s = app_buffer_alloc(sizeof(*s) + 4 * count);
    if (!s) {
        return BUSY;
    }
    s->irq = -1;
    s->count = count;
    s->loop = p[0] == 2;
    s->bank = p[1];
    s->mask = 0;
    for (unsigned i = 0; i < count; i++) {
        uint16_t bits = (p[8 + 2 * i] | (p[9 + 2 * i] << 8)) & mask;
        s->words[i] = bits | ((uint32_t)(mask ^ bits) << 16);
    }
    for (unsigned i = 0; i < 16; i++) {
        if (mask & (1u << i)) {
            if (!pins_take(RA_PIN(s->bank, i), PIN_SCOPE)) {
                drop_pattern(s);
                return BUSY;
            }
            s->mask |= 1u << i;
        }
    }
    s->irq = ra_irq_attach(RA_EVT_GPT3_OVF, pattern_end, s, 2);
    if (s->irq < 0) {
        drop_pattern(s);
        return BUSY;
    }
    ra_module_clock('D', 5, false);
    R_GPT3->GTWP = 0xa500;
    R_GPT3->GTCR = 0;
    R_GPT3->GTUDDTYC = 1;
    R_GPT3->GTCNT = 0;
    R_GPT3->GTST = 0;
    uint32_t ticks = (RA_CLK_PCLKD_HZ + hz / 2) / hz;
    R_GPT3->GTPR = ticks - 1;
    s->hz = (RA_CLK_PCLKD_HZ + ticks / 2) / ticks;
    const ra_dtc_xfer_t x = {
        .mode = s->loop ? RA_DTC_MODE_REPEAT : RA_DTC_MODE_NORMAL,
        .size = RA_DTC_SIZE_WORD,
        .src = s->words,
        .src_addr = RA_DTC_ADDR_INC,
        .src_is_repeat = s->loop,
        .dst = (void *)&port(s->bank)->PCNTR3,
        .count = count,
    };
    if (ra_dtc_setup(s->irq, &s->info, &x, 1) != RA_OK || ra_dtc_enable(s->irq) != RA_OK) {
        drop_pattern(s);
        return IO_ERROR;
    }
    for (unsigned i = 0; i < 16; i++) {
        if (mask & (1u << i)) {
            ra_pin_cfg(&(ra_pin_cfg_t){.pin = RA_PIN(s->bank, i), .dir_out = true});
        }
    }
    s->running = true;
    pattern = s;
    R_GPT3->GTCR = 1;
    return OK;
}

uint8_t pattern_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    if (n == 1 && !p[0]) {
        if (pattern) {
            drop_pattern(pattern);
        }
    } else if (n) {
        uint8_t error = start_pattern(p, n);
        if (error) {
            return error;
        }
    }
    uint32_t state[6] = {0};
    if (pattern) {
        state[0] = pattern->running;
        state[1] = pattern->loop;
        state[2] = pattern->hz;
        state[3] = pattern->count;
        state[4] = pattern->bank;
        state[5] = pattern->mask;
    }
    memcpy(out, state, sizeof(state));
    *size += sizeof(state);
    return OK;
}

/* 上升沿同时捕获 A 和清零计数器, 下降沿捕获 B. 两个时间戳都由
 * 硬件锁存, 中断只在每个完整周期到来时取数. 有限次采集避免长占 CPU. */
typedef struct {
    uint32_t pin, clock, wanted, count, error;
    uint32_t period, high, shortest, longest;
} meter_data_t;
typedef struct {
    meter_data_t data;
    R_GPT0_Type *g;
    int irq;
    bool first;
    uint32_t samples[][2];
} meter_t;
static meter_t *meter;

static void measure_edge(void *ctx)
{
    meter_t *s = ctx;
    R_GPT0_Type *g = s->g;
    if (s->data.count == s->data.wanted || s->data.error) {
        ra_irq_clear(s->irq);
        return;
    }
    /* 上升沿同时清零计数器, 捕获值是从 0 开始的最后一拍.
     * 分频大时差一拍很明显, 周期和高电平都按经过的拍数返回. */
    uint32_t period = g->GTCCR[0] + 1;
    uint32_t high = g->GTCCR[1] + 1;
    uint32_t flags = g->GTST;
    g->GTST = 0;
    meter_data_t *v = &s->data;
    if (!s->first) {
        s->first = true;
    } else if ((flags & 0x40u) || !(flags & 2u) || !period || high >= period || !high) {
        v->error = 1;
    } else {
        v->period = period;
        v->high = high;
        if (!v->count || period < v->shortest) {
            v->shortest = period;
        }
        if (period > v->longest) {
            v->longest = period;
        }
        if (v->count < 24) {
            s->samples[v->count][0] = period;
            s->samples[v->count][1] = high;
        }
        v->count++;
    }
    if (v->count == v->wanted || v->error) {
        /* 只停计数器仍会收到后面的输入边沿, 这里把捕获源也断开. */
        g->GTICASR = 0;
        g->GTICBSR = 0;
        g->GTCR = 0;
    }
    ra_irq_clear(s->irq);
}

static void drop_meter(void)
{
    R_GPT0_Type *g = meter->g;
    g->GTCR = 0;
    g->GTCSR = 0;
    g->GTICASR = 0;
    g->GTICBSR = 0;
    ra_irq_detach(meter->irq);
    pins_give(meter->data.pin, PIN_SCOPE);
    app_buffer_free(meter);
    meter = NULL;
    meter_timer = 0;
}

static uint8_t start_meter(const uint8_t *p, unsigned n)
{
    static const ra_event_t event[] = {
        0, RA_EVT_GPT1_CCMPA, RA_EVT_GPT2_CCMPA, 0, RA_EVT_GPT4_CCMPA,
        RA_EVT_GPT5_CCMPA, 0, RA_EVT_GPT7_CCMPA, RA_EVT_GPT8_CCMPA,
    };
    if (n != 4 || p[1] > 5) {
        return INVALID;
    }
    const route_t *r = lookup(p[0]);
    unsigned count = p[2] | (p[3] << 8);
    if (!r || !count || count > 1024) {
        return INVALID;
    }
    unsigned t = r->timer;
    if (meter || active[t][0] || active[t][1] || !pins_take(r->pin, PIN_SCOPE)) {
        return BUSY;
    }
    meter_t *s = app_buffer_alloc(sizeof(*s) + 8 * (count > 24 ? 24 : count));
    if (!s) {
        pins_give(r->pin, PIN_SCOPE);
        return BUSY;
    }
    memset(s, 0, sizeof(*s));
    s->data.pin = r->pin;
    s->data.wanted = count;
    s->data.clock = RA_CLK_PCLKD_HZ >> (2 * p[1]);
    s->g = timers[t];
    s->irq = ra_irq_attach(event[t], measure_edge, s, 1);
    if (s->irq < 0) {
        app_buffer_free(s);
        pins_give(r->pin, PIN_SCOPE);
        return BUSY;
    }
    meter = s;
    meter_timer = t;
    ra_module_clock('D', t >= 4 ? 6 : 5, false);
    R_GPT0_Type *g = s->g;
    g->GTWP = 0xa500;
    g->GTCR = 0;
    g->GTIOR = 0;
    g->GTUDDTYC = 1;
    g->GTCNT = 0;
    g->GTPR = t < 4 ? UINT32_MAX : UINT16_MAX;
    g->GTST = 0;
    ra_pin_cfg(&(ra_pin_cfg_t){.pin = r->pin, .psel = RA_PSEL_GPT});
    uint32_t rising = r->side ? 0x3000 : 0x300;
    g->GTICASR = rising;
    g->GTICBSR = rising << 2;
    g->GTCSR = rising;
    g->GTCR = (p[1] << 24) | 1;
    return OK;
}

uint8_t meter_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    if (n == 1 && !p[0]) {
        if (meter) {
            drop_meter();
        }
    } else if (n) {
        uint8_t error = start_meter(p, n);
        if (error) {
            return error;
        }
    }
    meter_data_t state = {0};
    if (meter) {
        __disable_irq();
        state = meter->data;
        __enable_irq();
        unsigned bytes = 8 * (state.count > 24 ? 24 : state.count);
        memcpy(out + sizeof(state), meter->samples, bytes);
        *size += bytes;
    }
    memcpy(out, &state, sizeof(state));
    *size += sizeof(state);
    return OK;
}

/* 读实际分配的 ICU 槽和 DTCE, 不读取外设数据寄存器, 也不清中断.
 * 功能占用和定时器是否还在计数分开看, 单次完成后仍可能持有引脚. */
void timing_resources(uint8_t *out)
{
    memset(out, 0, 44);
    for (unsigned i = 0; i < 32; i++) {
        unsigned reg = R_ICU->IELSR[i];
        unsigned code = reg & 31u;
        for (unsigned ev = 0; code && ev < RA_EVT_COUNT; ev++) {
            if (g_ra_event_tbl[ev].iels[i & 7] == code) {
                out[i] = (ev + 1) | ((reg & (1u << 24)) ? 0x80 : 0);
                break;
            }
        }
    }
    for (unsigned i = 1; i <= 8; i++) {
        if (active[i][0] || active[i][1]) {
            out[32 + i] = 1;
        }
    }
    if (meter_timer) {
        out[32 + meter_timer] = 2;
    }
    out[35] = pattern ? 3 : 0;
    out[38] = capture && capture->irq >= 0 ? (capture->lanes ? 4 : 5) : 0;
    out[41] = wave_running() ? 6 : 0;
    out[42] = capture != NULL;
    out[43] = trace && trace->mode && trace->state == WAITING;
}
