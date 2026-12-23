#include "ra_sci.h"

#include <string.h>

#include "ra_clock.h"
#include "ra_delay.h"
#include "ra_irq.h"

/* SCI 寄存器的位, 见 TRM 25.2. 不用头文件里的位域是因为这个头文件是好几个系列共用的, 名字对不上. */
#define SMR_CKS_SHIFT R_SCI0_SMR_CKS_Pos /* 时钟分频选择 */

#define SCR_TEIE  (1U << 2)
#define SCR_RE   (1U << 4)
#define SCR_TE   (1U << 5)
#define SCR_RIE  (1U << 6)
#define SCR_TIE  (1U << 7)

#define SSR_TEND (1U << 2)
#define SSR_PER  (1U << 3)
#define SSR_FER  (1U << 4)
#define SSR_ORER (1U << 5)
#define SSR_RDRF (1U << 6)
#define SSR_TDRE (1U << 7)

#define SCMR_DEFAULT 0xF2 /* 复位值, 8 位数据 */

#define SEMR_BRME  (1U << 2)
#define SEMR_ABCSE (1U << 3)
#define SEMR_ABCS  (1U << 4)
#define SEMR_NFEN  (1U << 5)
#define SEMR_BGDM  (1U << 6)

#define RXBUF_MASK (RA_SCI_RXBUF_SIZE - 1)

static R_SCI0_Type *const s_sci[RA_SCI_CH_MAX + 1] = {
    R_SCI0, R_SCI1, R_SCI2, R_SCI3, R_SCI4,
    R_SCI5, R_SCI6, R_SCI7, R_SCI8, R_SCI9,
};

/* 每个通道的 RXI / ERI 事件 */
static const ra_event_t s_evt_rxi[RA_SCI_CH_MAX + 1] = {
    RA_EVT_SCI0_RXI, RA_EVT_SCI1_RXI, RA_EVT_SCI2_RXI, RA_EVT_SCI3_RXI, 0,
    0, 0, 0, 0, RA_EVT_SCI9_RXI,
};
static const ra_event_t s_evt_eri[RA_SCI_CH_MAX + 1] = {
    RA_EVT_SCI0_ERI, RA_EVT_SCI1_ERI, RA_EVT_SCI2_ERI, RA_EVT_SCI3_ERI, 0,
    0, 0, 0, 0, RA_EVT_SCI9_ERI,
};

static bool ch_has_uart(uint8_t ch)
{
    /* 这颗芯片只有 SCI0 到 SCI3 和 SCI9 这几路, 中间的没有引出来 */
    return (ch <= RA_SCI_CH_MAX) && (ch <= 3 || ch == 9);
}

/* 波特率发生器参数 */
typedef struct {
    uint8_t cks;   /* SMR.CKS: PCLK 的分频比 4^cks */
    uint8_t brr;
    uint8_t semr;  /* SEMR 里和速率有关的位 */
    uint8_t mddr;
    uint8_t brme;
    uint32_t actual;
} baud_param_t;

/*
 * 算波特率. 一位的时长 = K * (BRR+1) * 4^CKS * (256/MDDR) 个 PCLKB 周期.
 * BGDM 和 ABCS 各把基数减半, ABCSE 用独立的 6 拍模式.
 * 优先用普通模式, 采样点最稳; 波特率太高够不着再降采样数.
 */
static bool baud_calc(uint32_t baud, baud_param_t *p)
{
    static const struct {
        uint8_t k;
        uint8_t semr;
    } mode[] = {
        {32, 0},
        {16, SEMR_BGDM},
        {8, SEMR_BGDM | SEMR_ABCS},
        {6, SEMR_ABCSE},
    };
    uint32_t m;
    uint32_t div;
    uint32_t d;
    uint8_t  i;
    uint8_t  n;

    if ((baud == 0UL) || (baud > 4000000UL)) {
        return false;
    }
    /* 24 MHz 下用 6 拍正好能配到 2M: 24 MHz / 6 * 128 / 256.
     * 按下面的顺序试会先选中 8 拍, MDDR 取 171, 硬件会跑到 2003906. */
    if ((RA_CLK_PCLKB_HZ == 24000000UL) && (baud == 2000000UL)) {
        *p = (baud_param_t){
            .cks = 0, .brr = 0, .semr = SEMR_ABCSE, .mddr = 128, .brme = 1, .actual = baud,
        };
        return true;
    }
    for (i = 0; i < sizeof(mode) / sizeof(mode[0]); i++) {
        for (n = 0; n < 4; n++) {
            div = RA_CLK_PCLKB_HZ >> (2U * n);
            if ((div / mode[i].k) < baud) {
                continue; /* 这个模式太慢, 够不着 */
            }
            d = div / (mode[i].k * baud); /* BRR + 1 */
            if (mode[i].semr == SEMR_ABCSE && (n != 0 || d != 1)) {
                continue;
            }
            if ((d == 0UL) || (d > 256UL)) {
                continue; /* 0 够不着, 超过 256 说明 BRR 放不下, 该换更大的分频 */
            }
            /* 用 MDDR 把取整的误差补回来: M = 256 * 波特率 * K * (BRR+1) / 分频后的时钟 */
            /* 四舍五入, 截断的话误差会翻倍 */
            m = (uint32_t)(((uint64_t)baud * mode[i].k * d * 256UL + (div >> 1)) / div);
            if (m < 128UL) {
                continue; /* MDDR 不能小于 128 */
            }
            p->cks  = n;
            p->brr  = (uint8_t)(d - 1UL);
            p->semr = mode[i].semr;
            if (m >= 256UL) {
                p->brme = 0; /* 刚好整除, 不用微调 */
                p->mddr = 255;
                m       = 256UL;
            } else {
                p->brme = 1;
                p->mddr = (uint8_t)m;
            }
            p->actual = (uint32_t)(((uint64_t)div * m) / ((uint64_t)mode[i].k * d * 256UL));
            return true;
        }
    }
    return false;
}

static void apply_baud(ra_sci_t *sci, const baud_param_t *p)
{
    sci->regs->SMR  = (uint8_t)(sci->regs->SMR & ~(3U << SMR_CKS_SHIFT)) | (uint8_t)(p->cks << SMR_CKS_SHIFT);
    sci->regs->SEMR = (uint8_t)((sci->regs->SEMR & SEMR_NFEN) | p->semr | (p->brme ? SEMR_BRME : 0U));
    sci->regs->BRR  = p->brr;
    sci->regs->MDDR = p->mddr;
}

static void rxi_isr(void *ctx)
{
    ra_sci_t *sci = ctx;
    uint16_t  next;

    /* DTC 刚收满时, 下一个字节可能也到了. 只有 RDRF 置位才取数据. */
    if ((sci->regs->SSR & SSR_RDRF) != 0U) {
        next = (uint16_t)((sci->rx_head + 1U) & RXBUF_MASK);
        if (next != sci->rx_tail) {
            sci->rx_buf[sci->rx_head] = (uint8_t)sci->regs->RDR;
            sci->rx_head = next;
        } else {
            (void)sci->regs->RDR;
            sci->rx_overrun++;
        }
    }
    ra_irq_clear(sci->irq_rxi);
}

static void eri_isr(void *ctx)
{
    ra_sci_t *sci = ctx;
    uint8_t   ssr = sci->regs->SSR;

    (void)sci->regs->RDR; /* 把出错的那一帧读掉 */

    /* 这几个标志要先读到 1 再写 0 才清得掉 */
    if ((ssr & SSR_PER) != 0U) {
        sci->regs->SSR = (uint8_t)(sci->regs->SSR & (uint8_t)~SSR_PER);
    }
    if ((ssr & SSR_FER) != 0U) {
        sci->regs->SSR = (uint8_t)(sci->regs->SSR & (uint8_t)~SSR_FER);
    }
    if ((ssr & SSR_ORER) != 0U) {
        sci->regs->SSR = (uint8_t)(sci->regs->SSR & (uint8_t)~SSR_ORER);
    }
    sci->rx_error++;
    ra_irq_clear(sci->irq_eri);
}

ra_status_t ra_sci_set_baud(ra_sci_t *sci, uint32_t baud)
{
    baud_param_t p;
    uint8_t      scr;

    if ((sci == NULL) || (sci->regs == NULL) || !baud_calc(baud, &p)) {
        return RA_ERR_PARAM;
    }

    /* 改速率的时候必须先把收发关掉 */
    scr         = sci->regs->SCR;
    sci->regs->SCR = 0;
    apply_baud(sci, &p);
    sci->regs->SCR = scr;

    sci->actual_baud = p.actual;
    return RA_OK;
}

ra_status_t ra_sci_init(ra_sci_t *sci, uint8_t ch, uint32_t baud, bool rx_irq)
{
    baud_param_t p;
    uint8_t      scr;
    uint8_t      ssr;
    int          irq;

    if ((sci == NULL) || !ch_has_uart(ch) || !baud_calc(baud, &p)) {
        return RA_ERR_PARAM;
    }

    memset(sci, 0, sizeof(*sci));
    sci->regs    = s_sci[ch];
    sci->ch      = ch;
    sci->irq_rxi = -1;
    sci->irq_eri = -1;

    ra_module_clock('B', (uint8_t)(31U - ch), false); /* MSTPCRB 的位号是 31 减通道号 */

    /* 初始化流程按 TRM 25.24, 改设置期间收发都要关着 */
    sci->regs->SCR  = 0;
    if (ch == 0) {
        sci->regs->FCR = 0; /* 只有 SCI0 带 FIFO */
    }
    sci->regs->SPMR = 0;
    sci->regs->SIMR1 = 0; /* 简单 IIC 模式关掉 */
    sci->regs->SMR  = 0;  /* 异步, 8 位, 无校验, 1 个停止位, 无多机 */
    sci->regs->SCMR = SCMR_DEFAULT;
    sci->regs->SNFR = 0;
    sci->regs->SEMR = SEMR_NFEN; /* RXD 开噪声滤波 */
    apply_baud(sci, &p);
    sci->actual_baud = p.actual;

    ra_delay_us(100); /* 让波特率发生器先跑起来 */

    scr = SCR_TE | SCR_RE;
    if (rx_irq) {
        irq = ra_irq_attach(s_evt_rxi[ch], rxi_isr, sci, 1);
        if (irq < 0) {
            return (ra_status_t)irq;
        }
        sci->irq_rxi = (int8_t)irq;
        irq = ra_irq_attach(s_evt_eri[ch], eri_isr, sci, 1);
        if (irq < 0) {
            ra_irq_detach(sci->irq_rxi);
            sci->irq_rxi = -1;
            return (ra_status_t)irq;
        }
        sci->irq_eri = (int8_t)irq;
        scr |= SCR_RIE;
    }
    /* 出错标志要先读到 1 再写 0 才清得掉, 其它标志保持读出来的样子 (给 1 等于不动它) */
    ssr = sci->regs->SSR;
    (void)sci->regs->RDR;
    sci->regs->SSR = (uint8_t)((ssr | SSR_TDRE | SSR_TEND) &
                               (uint8_t)~(SSR_PER | SSR_FER | SSR_ORER | SSR_RDRF));
    sci->regs->SCR = scr;
    return RA_OK;
}

int ra_sci_read(ra_sci_t *sci, uint8_t *buf, size_t len)
{
    size_t n = 0;

    if ((sci == NULL) || (sci->regs == NULL) || (buf == NULL)) {
        return 0;
    }
    /* 轮询模式下直接看 RDRF */
    if (sci->irq_rxi < 0) {
        while ((n < len) && ((sci->regs->SSR & SSR_RDRF) != 0U)) {
            buf[n++] = (uint8_t)sci->regs->RDR;
        }
        return (int)n;
    }
    while ((n < len) && (sci->rx_tail != sci->rx_head)) {
        buf[n++] = sci->rx_buf[sci->rx_tail];
        sci->rx_tail = (uint16_t)((sci->rx_tail + 1U) & RXBUF_MASK);
    }
    return (int)n;
}

void ra_sci_rx_clear(ra_sci_t *sci)
{
    if ((sci == NULL) || (sci->regs == NULL)) {
        return;
    }
    sci->rx_tail = sci->rx_head;
    (void)sci->regs->RDR;
}

ra_status_t ra_sci_write(ra_sci_t *sci, const uint8_t *buf, size_t len, uint32_t timeout_ms)
{
    uint32_t t0 = ra_millis();
    size_t   i;

    if ((sci == NULL) || (sci->regs == NULL) || (buf == NULL)) {
        return RA_ERR_PARAM;
    }
    for (i = 0; i < len; i++) {
        while ((sci->regs->SSR & SSR_TDRE) == 0U) {
            if ((timeout_ms > 0UL) && ra_timeout(t0, timeout_ms)) {
                return RA_ERR_TIMEOUT;
            }
        }
        sci->regs->TDR = buf[i];
    }
    return RA_OK;
}

ra_status_t ra_sci_flush(const ra_sci_t *sci, uint32_t timeout_ms)
{
    uint32_t t0 = ra_millis();

    if ((sci == NULL) || (sci->regs == NULL)) {
        return RA_ERR_PARAM;
    }
    while ((sci->regs->SSR & SSR_TEND) == 0U) {
        if ((timeout_ms > 0UL) && ra_timeout(t0, timeout_ms)) {
            return RA_ERR_TIMEOUT;
        }
    }
    return RA_OK;
}
