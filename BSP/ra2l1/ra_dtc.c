#include "ra_dtc.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "R7FA2L1AB.h"

#include "ra_clock.h"
#include "ra_delay.h"

/*
 * DTC 向量表: 32 项, 每项是"这个向量号的传输信息首地址".
 * 放在 .dtc_vectors 段里, 链接脚本把这个段排在 RAM 最前面, 基址正好 1 KB 对齐 (手册 15.2.8 的要求).
 */
static uint32_t s_vector[RA_IRQ_COUNT]
    __attribute__((section(".dtc_vectors"), aligned(1024)));
static bool s_ready;

_Static_assert(sizeof(ra_dtc_info_t) == 16 && offsetof(ra_dtc_info_t, mra) == 3 &&
               offsetof(ra_dtc_info_t, cra) == 14, "DTC descriptor layout");

/* MRA (传输信息 +3) 的位, 手册 15.2.1 */
#define MRA_MD_SHIFT 6 /* 传输模式 */
#define MRA_SZ_SHIFT 4 /* 数据宽度 */
#define MRA_SM_SHIFT 2 /* 源地址走法 */

/* MRB (传输信息 +2) 的位, 手册 15.2.2 */
#define MRB_CHNE     (1U << 7) /* 链式传输使能 */
#define MRB_CHNS     (1U << 6) /* 链式时机: 1 = 本级计数到头才链 */
#define MRB_DISEL    (1U << 5) /* 1 = 每传一次都打断 CPU */
#define MRB_DTS      (1U << 4) /* 重复区/块区在源这一头 */
#define MRB_DM_SHIFT 2         /* 目的地址走法 */

/* IELSRn 里的位, 手册 12.2.6 */
#define IELSR_IR   (1UL << 16) /* 中断标志 */
#define IELSR_DTCE (1UL << 24) /* 1 = 这个槽位的事件交给 DTC */
#define IELSR_IELS 0x1FUL      /* [4:0] 事件选择码, 0 表示没接事件 */

/* DTCCR 的位, 手册 15.2.7 */
#define DTCCR_RRS      (1U << 4) /* 1 = 连着两次是同一个向量号时, 跳过读向量表和传输信息 (15.4.1) */
#define DTCCR_RESERVED (1U << 3) /* 这一位读出来是 1, 写的时候也要写 1 */

/* 模块停止位 */
#define MSTP_DTC_REG 'A'
#define MSTP_DTC_BIT 22 /* MSTPCRA.MSTPA22, 复位后 DTC 是停着的 */

static bool active(int irq)
{
    uint32_t status = R_DTC->DTCSTS;
    return ((status & R_DTC_DTCSTS_ACT_Msk) != 0UL) &&
           ((status & R_DTC_DTCSTS_VECN_Msk) == (uint32_t)irq);
}

static bool xfer_valid(const ra_dtc_xfer_t *x)
{
    uint32_t align;

    if ((x->mode > RA_DTC_MODE_BLOCK) || (x->size > RA_DTC_SIZE_WORD) ||
        (x->src_addr > RA_DTC_ADDR_DEC) || (x->dst_addr > RA_DTC_ADDR_DEC) ||
        (x->src == NULL) || (x->dst == NULL)) {
        return false;
    }
    /* 手册 15.2.3: 传 16 位要求地址是偶数, 传 32 位要求地址是 4 的倍数, 不对齐是禁止的 */
    align = (x->size == RA_DTC_SIZE_WORD) ? 4UL : ((x->size == RA_DTC_SIZE_HALFWORD) ? 2UL : 1UL);
    if ((((uint32_t)x->src & (align - 1UL)) != 0UL) || (((uint32_t)x->dst & (align - 1UL)) != 0UL)) {
        return false;
    }
    if (x->mode == RA_DTC_MODE_REPEAT) {
        if (x->count > 256U) {
            return false; /* 重复模式的计数只有 8 位 (CRAL) */
        }
    } else if (x->mode == RA_DTC_MODE_BLOCK) {
        if (x->block_size > 256U) {
            return false; /* 块大小也只有 8 位 (CRAH) */
        }
    }
    return true;
}

/* 把一份传输参数翻成 DTC 认的 16 字节. last = 是不是链式的最后一级 */
static void fill_info(ra_dtc_info_t *info, const ra_dtc_xfer_t *x, bool last)
{
    uint8_t  mra;
    uint8_t  mrb;
    uint16_t cnt8;

    mra = (uint8_t)(((uint32_t)x->mode << MRA_MD_SHIFT) | ((uint32_t)x->size << MRA_SZ_SHIFT) |
                    ((uint32_t)x->src_addr << MRA_SM_SHIFT));
    mrb = (uint8_t)(((last ? 0UL : MRB_CHNE) |
                     ((!last && x->chain_on_last) ? MRB_CHNS : 0UL) |
                     (x->irq_each ? MRB_DISEL : 0UL) |
                     (x->src_is_repeat ? MRB_DTS : 0UL) |
                     ((uint32_t)x->dst_addr << MRB_DM_SHIFT)));

    info->reserved = 0;
    info->mrb      = mrb;
    info->mra      = mra;
    info->src      = x->src;
    info->dst      = x->dst;
    info->crb      = 0;
    info->cra      = x->count;
    if (x->mode == RA_DTC_MODE_REPEAT) {
        /* 重复模式: CRAH 是次数, CRAL 是往下数的计数器, 手册要求两个写一样的值. 写 0 表示 256 */
        cnt8     = (uint16_t)(x->count & 0xFFU);
        info->cra = (uint16_t)((cnt8 << 8) | cnt8);
    } else if (x->mode == RA_DTC_MODE_BLOCK) {
        /* 块模式: CRAH/CRAL 是一块有几个单元, CRB 是要传几块 */
        cnt8     = (uint16_t)(x->block_size & 0xFFU);
        info->cra = (uint16_t)((cnt8 << 8) | cnt8);
        info->crb = x->count;
    }
}

ra_status_t ra_dtc_init(void)
{
    uint32_t i;

    if (s_ready) {
        return RA_OK; /* 别把正在用的向量表清空 */
    }
    ra_module_clock(MSTP_DTC_REG, MSTP_DTC_BIT, false); /* 停着的时候寄存器不让访问 (15.9) */

    /* 向量表基址的低 10 位必须是 0. 链接脚本没排对的话在这里拦下来, 不然 DTC 会读错地方 */
    if (((uint32_t)s_vector & 0x3FFUL) != 0UL) {
        return RA_ERR_STATE;
    }

    memset(s_vector, 0, sizeof(s_vector)); /* 这个段不在 .bss 里, 启动代码不会帮着清零 */

    R_DTC->DTCST    = 0;
    R_DTC->DTCCR    = DTCCR_RESERVED; /* RRS = 0: 每次触发都读一遍传输信息, 软件改了什么下次一定生效 */

    /* 写完读回核对, 这颗芯片刚放开模块时钟那会儿偶发丢写 (ra_clock.c 里也这么防) */
    for (i = 0; i < 3U; i++) {
        R_DTC->DTCVBR = (uint32_t)s_vector;
        if (R_DTC->DTCVBR == (uint32_t)s_vector) {
            break;
        }
        ra_delay_us(10);
    }
    if (R_DTC->DTCVBR != (uint32_t)s_vector) {
        return RA_ERR_IO;
    }

    R_DTC->DTCST = 1; /* 模块启动: 开始接收传输请求 */
    s_ready = (R_DTC->DTCST == 1U);
    return s_ready ? RA_OK : RA_ERR_IO;
}

ra_status_t ra_dtc_setup(int irq, ra_dtc_info_t *info, const ra_dtc_xfer_t *xfer, uint8_t stages)
{
    uint8_t i;
    uintptr_t start = (uintptr_t)info;
    size_t bytes = stages * sizeof(*info);

    /* 整条链都要放得下. RAM 开头的向量表也不能拿来放传输信息. */
    if ((irq < 0) || (irq >= RA_IRQ_COUNT) || (xfer == NULL) || (stages == 0U) ||
        (start < RA_DTC_SRAM_BASE) || (start > RA_DTC_SRAM_BASE + RA_DTC_SRAM_SIZE - bytes) ||
        ((start & 3UL) != 0UL) ||
        ((start < (uintptr_t)(s_vector + RA_IRQ_COUNT)) && (start + bytes > (uintptr_t)s_vector))) {
        return RA_ERR_PARAM;
    }
    if (!s_ready || !ra_irq_supports_dtc(irq)) {
        return RA_ERR_STATE;
    }
    if (ra_dtc_is_enabled(irq) || active(irq)) {
        return RA_ERR_BUSY;
    }
    for (i = 0; i < stages; i++) {
        if (!xfer_valid(&xfer[i]) || ((i + 1U < stages) && !xfer[i].chain_next)) {
            return RA_ERR_PARAM;
        }
    }

    /* 表 15.9 第 1 步: 改传输信息之前先把 RRS 清 0.
     * RRS = 1 时 DTC 会跳过读取, 继续用它内部那份旧的, 软件改了也不认 */
    R_DTC->DTCCR = DTCCR_RESERVED;

    for (i = 0; i < stages; i++) {
        fill_info(&info[i], &xfer[i], (bool)(i == (uint8_t)(stages - 1U)));
    }
    s_vector[irq] = (uint32_t)&info[0]; /* 表 15.9 第 3 步: 向量表里填传输信息的首地址 */
    return RA_OK;
}

ra_status_t ra_dtc_enable(int irq)
{
    uint32_t iels;

    if ((irq < 0) || (irq >= RA_IRQ_COUNT)) {
        return RA_ERR_PARAM;
    }
    iels = R_ICU->IELSR[irq];
    if (!s_ready || !ra_irq_supports_dtc(irq) || ((iels & IELSR_IELS) == 0UL)) {
        return RA_ERR_STATE;
    }
    if (((iels & IELSR_DTCE) != 0UL) || active(irq)) {
        return RA_ERR_BUSY;
    }
    if (s_vector[irq] == 0UL) {
        return RA_ERR_STATE; /* 还没配传输信息, 先 ra_dtc_setup() */
    }

    /*
     * 分两次写, 都是手册 12.2.6 的规矩: IR 位不许写 1, 要清它 (写 0) 之前 DTCE 必须先是 0.
     * 第 1 次: DTCE 清 0, 顺手把旧的中断标志清掉, 不然一使能就先被一个陈旧的中断打断.
     * (这时外设的中断使能还没开, 表 15.9 把它排在最后一步, 所以两写之间不会冒出新事件)
     */
    __DMB(); /* 向量表和传输信息都写好了再交给 DTC */
    R_ICU->IELSR[irq] = iels & ~(IELSR_DTCE | IELSR_IR);
    NVIC_ClearPendingIRQ((IRQn_Type)irq);

    /* 第 2 次: 表 15.9 第 5 步, 置 DTCE. IR 这时已经是 0, 写 0 等于没动它.
     * NVIC 里也要使能, 传完那一下要靠它打断 CPU */
    R_ICU->IELSR[irq] = (iels & ~(IELSR_DTCE | IELSR_IR)) | IELSR_DTCE;
    NVIC_EnableIRQ((IRQn_Type)irq);
    return RA_OK;
}

void ra_dtc_disable(int irq)
{
    if (!s_ready || (irq < 0) || (irq >= RA_IRQ_COUNT)) {
        return;
    }
    /* 硬件已经交回 CPU 时别误清后续的外设中断. 写 DTCE 时也不能把 IR=1 写回去. */
    if (ra_dtc_is_enabled(irq)) {
        R_ICU->IELSR[irq] &= ~(IELSR_DTCE | IELSR_IR);
    }
    while (active(irq)) {
        /* 关掉新请求之后, 已经接受的那一次还可能在写回 SRAM. */
    }
    __DMB();
}

void ra_dtc_release(int irq)
{
    if (s_ready && (irq >= 0) && (irq < RA_IRQ_COUNT)) {
        ra_dtc_disable(irq);
        s_vector[irq] = 0;
    }
}

bool ra_dtc_is_enabled(int irq)
{
    if ((irq < 0) || (irq >= RA_IRQ_COUNT)) {
        return false;
    }
    return (R_ICU->IELSR[irq] & IELSR_DTCE) != 0UL;
}

uint16_t ra_dtc_remaining(const ra_dtc_info_t *info)
{
    uint32_t md;

    if (info == NULL) {
        return 0;
    }
    md = (info->mra >> MRA_MD_SHIFT) & 3U;
    if (md == (uint32_t)RA_DTC_MODE_NORMAL) {
        return info->cra; /* 普通模式: 16 位整个都是计数, 传完是 0 */
    }
    if (md == (uint32_t)RA_DTC_MODE_BLOCK) {
        return info->crb; /* 块模式: 数的是还剩几块, 传完是 0. CRAL 每搬完一块都重装, 看它没用 */
    }
    uint16_t remaining = info->cra & 0xFFU;
    return remaining ? remaining : 256U;
}
