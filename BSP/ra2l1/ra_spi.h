/*
 * SPI 主机 (轮询, 全双工).
 *
 * 一个通道一个 ra_spi_t, 由调用方静态分配. 片选不在驱动里管: 板级用 GPIO 拉低,
 * 调 ra_spi_transfer() 传一整段, 再拉高. 这样一条命令序列可以自由拆成几段传输.
 *
 * 时钟: PCLKB / (2 * (SPBR+1) * 2^BRDV). 这里只用 BRDV=0, 精度不够再开 BRDV.
 */
#ifndef RA_SPI_H
#define RA_SPI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "R7FA2L1AB.h"
#include "ra_status.h"

#define RA_SPI_CH_MAX 2

typedef enum {
    RA_SPI_MODE0 = 0, /* CPOL=0 CPHA=0, 大多数 Flash 和传感器用这个 */
    RA_SPI_MODE1 = 1,
    RA_SPI_MODE2 = 2,
    RA_SPI_MODE3 = 3,
} ra_spi_mode_t;

typedef struct {
    R_SPI0_Type *regs;
    uint32_t     hz;
} ra_spi_t;

/* 初始化成主机, 8 位帧, MSB 在前. 引脚复用不在这里做, 由板级先配好. */
ra_status_t ra_spi_init(ra_spi_t *spi, uint8_t ch, uint32_t hz, ra_spi_mode_t mode);

/*
 * 全双工传输 len 个字节: tx[i] 发出去, 同时收回来的字节放进 rx[i] (rx 给 NULL 就丢弃).
 * 调用方负责在前后拉片选. 轮询实现, len 太长会占着 CPU.
 */
ra_status_t ra_spi_transfer(ra_spi_t *spi, const uint8_t *tx, uint8_t *rx, size_t len);

#endif
