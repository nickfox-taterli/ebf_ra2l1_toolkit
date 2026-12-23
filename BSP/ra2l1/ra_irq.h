/*
 * ICU 中断分配.
 *
 * RA2L1 的 32 个 IRQ 槽位不是固定给某个外设的, 而是通过 IELSRn 寄存器软件挑一个事件接上去.
 * 这里把"找空闲槽位 + 查表拿事件选择码 + 配 NVIC"包起来, 驱动只管说"我要 SCI1_RXI 中断".
 *
 * 以后加外设中断不用再改 startup.c 的向量表, 那 32 个入口都是跳板, 统一走 ra_irq_dispatch().
 * 跑在任务上下文里调用, 不要在中断里调 attach/detach.
 */
#ifndef RA_IRQ_H
#define RA_IRQ_H

#include <stdbool.h>
#include <stdint.h>

#include "R7FA2L1AB.h"
#include "ra_irq_events.h"
#include "ra_status.h"

/* 中断回调. 在中断上下文里跑, 要短, 里面只能用 FromISR 版本的 FreeRTOS 接口. */
typedef void (*ra_irq_fn_t)(void *ctx);

#define RA_IRQ_COUNT    32
#define RA_IRQ_PRIO_MAX 3 /* 数值越大优先级越低, 芯片只有 2 位优先级 */

/*
 * 把一个外设事件挂到一个空闲的 IRQ 槽位上.
 * ev:   事件, 见 ra_irq_events.h
 * fn:   中断回调, ctx 会原样回传给它
 * prio: 0 最高, RA_IRQ_PRIO_MAX 最低
 * 返回槽位号 (0..31), 失败返回负的 ra_status_t.
 * 事件不能当 CPU 中断用 (ra_irq_events.h 里没标 RA_EVT_F_NVIC) 或者槽位全占满了, 都会失败.
 *
 * 回调的最后要自己把中断源清掉, 然后调 ra_irq_clear().
 *
 * 要让 DTC 接管这个槽位 (ra_dtc.h): 用这里拿到的槽位号去 ra_dtc_setup() + ra_dtc_enable().
 * 那之后回调只在整轮传输结束时才被调, 不是每来一个事件调一次.
 */
int  ra_irq_attach(ra_event_t ev, ra_irq_fn_t fn, void *ctx, uint8_t prio);
void ra_irq_detach(int irq);
bool ra_irq_supports_dtc(int irq);

/* 清掉这个槽位的中断标志. 顺序是先清外设里的源, 再调这个.
 * 手册 12.2.6 要求清 IR 之前 DTCE 必须是 0: 普通模式整轮传完硬件已经把 DTCE 清了, 这时调没问题;
 * 但 MRB.DISEL = 1 (每传一次都打断) 的时候 DTCE 还是 1, 回调里就别调它了. */
static inline void ra_irq_clear(int irq)
{
    if ((irq >= 0) && (irq < RA_IRQ_COUNT)) {
        R_ICU->IELSR_b[irq].IR = 0;
    }
}

/* 供 startup.c 里的跳板调用, 应用不要碰. */
void ra_irq_dispatch(int irq);

/* 32 个槽位的清单, startup.c 和 ra_irq.c 共用, 保证向量表和跳板函数一一对应. */
#define RA_IRQ_LIST(X)    \
    X(0) X(1) X(2) X(3)   \
    X(4) X(5) X(6) X(7)   \
    X(8) X(9) X(10) X(11) \
    X(12) X(13) X(14) X(15) \
    X(16) X(17) X(18) X(19) \
    X(20) X(21) X(22) X(23) \
    X(24) X(25) X(26) X(27) \
    X(28) X(29) X(30) X(31)

#endif
