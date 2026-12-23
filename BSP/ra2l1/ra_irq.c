#include "ra_irq.h"

#include <stddef.h>

#include "R7FA2L1AB.h"
#include "ra_dtc.h"

/* 32 个跳板函数, 名字和向量表里的 IRQn_Handler 对上. */
#define RA_IRQ_DEF(n) void IRQ##n##_Handler(void) { ra_irq_dispatch(n); }
RA_IRQ_LIST(RA_IRQ_DEF)

typedef struct {
    ra_irq_fn_t fn;
    void       *ctx;
} ra_irq_slot_t;

static ra_irq_slot_t s_slot[RA_IRQ_COUNT];
static uint32_t s_dtc_allowed; /* 有些事件只能进 CPU, 每个槽位记一位 */

bool ra_irq_supports_dtc(int irq)
{
    return (irq >= 0) && (irq < RA_IRQ_COUNT) && ((s_dtc_allowed & (1UL << irq)) != 0);
}

void ra_irq_dispatch(int irq)
{
    if ((irq >= 0) && (irq < RA_IRQ_COUNT) && (s_slot[irq].fn != NULL)) {
        s_slot[irq].fn(s_slot[irq].ctx);
    }
}

int ra_irq_attach(ra_event_t ev, ra_irq_fn_t fn, void *ctx, uint8_t prio)
{
    const ra_event_info_t *info;
    int      n;

    if (((unsigned)ev >= RA_EVT_COUNT) || (fn == NULL) || (prio > RA_IRQ_PRIO_MAX)) {
        return RA_ERR_PARAM;
    }
    info = &g_ra_event_tbl[ev];
    if ((info->flags & RA_EVT_F_NVIC) == 0) {
        return RA_ERR_NOSYS;
    }

    /*
     * 同一个事件在 8 个组里的选择码不一样, 槽位号 mod 8 决定用哪一组. 挑第一个能用的空闲槽.
     * 这里只接事件, DTCE 位不动 (保持 0): 那一位归 ra_dtc 管, 传输信息写好了才能置 1,
     * 不然 DTC 一被触发就会去读一张空向量表.
     */
    /* SCI3_RXI 只能选组 0. GPT0_OVF 还能选组 4, 优先从那里找,
     * 避免先启动 CAN 和 SCI0 时占完 SCI3 能用的四个槽. */

    for (int i = 0; i < RA_IRQ_COUNT; i++) {
        n = i;
        if (ev == RA_EVT_GPT0_OVF) {
            /* 先 4,12,20,28, 再 0,8,16,24. */
            n = ((i % 4) * 8) + (i < 4 ? 4 : 0);
            if (i >= 8) {
                break;
            }
        }
        if ((info->iels[n & 7] == 0) || (s_slot[n].fn != NULL)) {
            continue;
        }

        NVIC_DisableIRQ((IRQn_Type)n);
        R_ICU->IELSR[n] = 0;         /* 先把事件断开 */
        R_ICU->IELSR_b[n].IR = 0;    /* 清掉旧标志 */
        NVIC_ClearPendingIRQ((IRQn_Type)n);

        s_slot[n].fn  = fn;
        s_slot[n].ctx = ctx;
        if ((info->flags & RA_EVT_F_DTC) != 0) {
            s_dtc_allowed |= 1UL << n;
        }
        R_ICU->IELSR[n] = info->iels[n & 7];

        NVIC_SetPriority((IRQn_Type)n, prio);
        NVIC_EnableIRQ((IRQn_Type)n);
        return n;
    }
    return RA_ERR_BUSY;
}

void ra_irq_detach(int irq)
{
    if ((irq < 0) || (irq >= RA_IRQ_COUNT)) {
        return;
    }
    NVIC_DisableIRQ((IRQn_Type)irq);
    ra_dtc_release(irq); /* 下一个占用这个槽位的事件不能沿用旧传输 */
    s_dtc_allowed &= ~(1UL << irq);
    R_ICU->IELSR[irq]      = 0;
    R_ICU->IELSR_b[irq].IR = 0;
    NVIC_ClearPendingIRQ((IRQn_Type)irq);
    s_slot[irq].fn  = NULL;
    s_slot[irq].ctx = NULL;
}
