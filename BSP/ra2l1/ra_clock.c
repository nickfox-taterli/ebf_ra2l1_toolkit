#include "ra_clock.h"

#include <stddef.h>

#include "R7FA2L1AB.h"

#include "ra_delay.h"

/* PRCR 的保护位: PRC0 管时钟相关寄存器 (含 MSTP), PRC1 管低功耗模式相关寄存器 */
#define PRCR_KEY   0xA500U
#define PRCR_CGC   (1UL << 0)
#define PRCR_LPM   (1UL << 1)

#define OSCSF_HOCOSF (1UL << 0)
#define OSC_WAIT_LOOPS 500000UL

static void prcr_unlock(void)
{
    R_SYSTEM->PRCR = (uint16_t)(PRCR_KEY | PRCR_CGC | PRCR_LPM);
}

static void prcr_lock(void)
{
    R_SYSTEM->PRCR = (uint16_t)PRCR_KEY;
}

void ra_module_clock(uint8_t reg, uint8_t bit, bool stop)
{
    volatile uint32_t *p;
    uint32_t mask;
    int      attempt;

    switch (reg) {
        case 'A': p = &R_MSTP->MSTPCRA; break;
        case 'B': p = &R_MSTP->MSTPCRB; break;
        case 'C': p = &R_MSTP->MSTPCRC; break;
        case 'D': p = &R_MSTP->MSTPCRD; break;
        default: return;
    }
    if (bit > 31) {
        return;
    }
    mask = 1UL << bit;

    /*
     * 写完要读回核对: 上板实测, 模块时钟放开后的头几次寄存器写会被静默丢掉
     * (SPI/IIC/CAN 都踩过), 有时丢的就是 MSTPCRB 这一次写本身, 时钟根本没放开,
     * 后面外设寄存器的所有写都会被忽略. 所以这里重试到位才返回.
     */
    for (attempt = 0; attempt < 3; attempt++) {
        prcr_unlock();
        if (stop) {
            *p |= mask;  /* 1 = 停时钟 */
        } else {
            *p &= ~mask; /* 0 = 放时钟 */
        }
        prcr_lock();

        if ((*p & mask) == (stop ? mask : 0u)) {
            /* 时钟真正切过去了, 等几拍再让外设访问寄存器 */
            ra_delay_us(2);
            (void)*p;
            return;
        }
        ra_delay_us(100);
    }
}

ra_status_t ra_clock_init(void)
{
    uint32_t timeout;

    R_FACI_LP->DFLCTL = 1; /* 数据 Flash 可读 */
    (void)R_FACI_LP->DFLCTL;

    prcr_unlock();

    R_FACI_LP->PFBER = 1; /* Flash 预取缓冲 */

    /*
     * 分频: ICLK 和 PCLKD 不分频 (48 MHz), PCLKB 二分频 (24 MHz).
     * 位域: PCKD[2:0], PCKB[10:8], ICK[26:24].
     */
    R_SYSTEM->SCKDIVCR = (1UL << 8);

    /* 启动 HOCO, 频率由 OFS1 选择 */
    R_SYSTEM->HOCOCR = 0;
    timeout = OSC_WAIT_LOOPS;
    while (((R_SYSTEM->OSCSF & OSCSF_HOCOSF) == 0UL) && (timeout > 0UL)) {
        timeout--;
    }

    if (!timeout) {
        prcr_lock();
        return RA_ERR_TIMEOUT;
    }
    /* 高速模式 (复位默认就是), 等切换完成 */
    R_SYSTEM->OPCCR = 0;
    timeout = OSC_WAIT_LOOPS;
    while (((R_SYSTEM->OPCCR_b.OPCMTSF) != 0UL) && (timeout > 0UL)) {
        timeout--;
    }

    if (!timeout || R_SYSTEM->OPCCR_b.OPCM != 0) {
        prcr_lock();
        return RA_ERR_TIMEOUT;
    }
    /* 先配好 Code Flash 和 Data Flash 的等待周期, 再提速. */
    R_SYSTEM->MEMWAIT = 1;
    R_FACI_LP->FLDWAITR = 1;
    (void)R_FACI_LP->FLDWAITR;
    __DSB();
    R_SYSTEM->SCKSCR = 0; /* HOCO */
    (void)R_SYSTEM->SCKSCR;
    __ISB();
    prcr_lock();
    return R_SYSTEM->SCKSCR == 0 ? RA_OK : RA_ERR_TIMEOUT;
}
