#include "ra_spi.h"

#include <string.h>

#include "ra_clock.h"
#include "ra_delay.h"

/* 寄存器位, 见 TRM 28.2 */
#define SPCR_SPMS  (1U << 7) /* 串行外设模式, 0 = SPI */
#define SPCR_MSTR  (1U << 3)
#define SPCR_SPE   (1U << 6)

#define SPSR_SPTEF (1U << 5) /* 发送缓冲空 */
#define SPSR_SPRF  (1U << 7) /* 接收缓冲满 */
#define SPSR_OVRF  (1U << 0)
#define SPSR_MODF  (1U << 1)
#define SPSR_PERF  (1U << 2)
#define SPSR_UDRF  (1U << 3)

#define SPDCR_SPBYT (1U << 6) /* 8 位访问, bit6 (TRM 28.2.7), 别写成 bit7, 那是保留位 */

#define SPCMD_CPHA  (1U << 15)
#define SPCMD_CPOL  (1U << 14)
#define SPCMD_BRDV_SHIFT 2
#define SPCMD_SSLA_SHIFT 4
#define SPCMD_SPB_SHIFT 8

#define SPI_WAIT_LOOPS 100000UL

static R_SPI0_Type *const s_spi[RA_SPI_CH_MAX] = { R_SPI0, R_SPI1 };

ra_status_t ra_spi_init(ra_spi_t *spi, uint8_t ch, uint32_t hz, ra_spi_mode_t mode)
{
    uint32_t spbr;
    uint16_t cmd;
    int      attempt;

    if ((spi == NULL) || (ch >= RA_SPI_CH_MAX) || (hz == 0UL)) {
        return RA_ERR_PARAM;
    }

    memset(spi, 0, sizeof(*spi));
    spi->regs = s_spi[ch];

    /* 模块时钟门控: MSTPCRB 里 SPI1 是 bit18, SPI0 是 bit19 */
    ra_module_clock('B', (uint8_t)(19U - ch), false);

    /* 位率: PCLKB / (2 * (SPBR + 1)), BRDV = 0 */
    spbr = (RA_CLK_PCLKB_HZ / (2UL * hz));
    if (spbr > 0UL) {
        spbr--; /* SPBR = 分频 - 1 */
    }
    if (spbr > 255UL) {
        spbr = 255UL;
    }
    spi->hz = RA_CLK_PCLKB_HZ / (2UL * (spbr + 1UL));

    /* SPCMD0: 8 位, MSB 在前, 模式 0/3, 片选用软件所以 SSLA 随便填 */
    cmd = (uint16_t)(7U << SPCMD_SPB_SHIFT); /* 8 位帧 */
    if ((mode == RA_SPI_MODE2) || (mode == RA_SPI_MODE3)) {
        cmd |= SPCMD_CPOL;
    }
    if ((mode == RA_SPI_MODE1) || (mode == RA_SPI_MODE3)) {
        cmd |= SPCMD_CPHA;
    }

    /*
     * 配置写完要核对一遍: 模块时钟刚放开时, 头几次寄存器写会被静默丢掉
     * (上板实测 SPCMD0/SPDCR 读回默认值), 不对就整个重来.
     */
    for (attempt = 0; attempt < 3; attempt++) {
        spi->regs->SPCR = 0; /* 改设置期间必须关掉 */

        spi->regs->SPDCR = SPDCR_SPBYT; /* 8 位访问 */
        spi->regs->SSLP  = 0;           /* 片选低有效 (虽然我们用软件片选) */
        spi->regs->SPPCR = 0;
        spi->regs->SPCKD = 0;           /* 时钟延迟 1 个 SPI 时钟 */
        spi->regs->SSLND = 0;           /* 片选取消延迟 1 个 SPI 时钟 */
        spi->regs->SPND  = 0;
        spi->regs->SPCR2 = 0;
        spi->regs->SPCR3 = 0;
        spi->regs->SPBR  = (uint8_t)spbr;
        spi->regs->SPCMD[0] = cmd;
        for (uint8_t k = 1; k < 8; k++) {
            spi->regs->SPCMD[k] = 0;
        }
        spi->regs->SPCR = SPCR_MSTR | SPCR_SPE;

        if (((spi->regs->SPDCR & SPDCR_SPBYT) != 0U) && (spi->regs->SPCMD[0] == cmd) &&
            (spi->regs->SPBR == (uint8_t)spbr)) {
            return RA_OK;
        }
        ra_delay_us(100);
    }
    return RA_ERR_IO;
}

ra_status_t ra_spi_transfer(ra_spi_t *spi, const uint8_t *tx, uint8_t *rx, size_t len)
{
    size_t i;

    if ((spi == NULL) || ((tx == NULL) && (rx == NULL))) {
        return RA_ERR_PARAM;
    }

    for (i = 0; i < len; i++) {
        uint32_t wait = SPI_WAIT_LOOPS;

        /* 等发送缓冲空, 再写入一个字节 (写 SPDR 会启动一次全双工交换) */
        while (((spi->regs->SPSR & SPSR_SPTEF) == 0U) && (wait > 0UL)) {
            wait--;
        }
        if (wait == 0UL) {
            return RA_ERR_TIMEOUT;
        }
        /* SPBYT=1 模式下必须用字节视图 SPDR_BY, 写 32 位的 SPDR 行为未定义 */
        spi->regs->SPDR_BY = (tx != NULL) ? tx[i] : 0xFFu;

        /* 等接收缓冲满, 读出来才算一次交换完成 */
        wait = SPI_WAIT_LOOPS;
        while (((spi->regs->SPSR & SPSR_SPRF) == 0U) && (wait > 0UL)) {
            wait--;
        }
        if (wait == 0UL) {
            return RA_ERR_TIMEOUT;
        }
        {
            uint8_t r = spi->regs->SPDR_BY;
            if (rx != NULL) {
                rx[i] = r;
            }
        }
    }

    /* 检查一下有没有溢出/模式错误, 有的话清掉并报错 */
    if ((spi->regs->SPSR & (SPSR_OVRF | SPSR_MODF | SPSR_PERF | SPSR_UDRF)) != 0U) {
        spi->regs->SPSR = 0; /* 这些标志写 0 清掉 */
        return RA_ERR_IO;
    }
    return RA_OK;
}
