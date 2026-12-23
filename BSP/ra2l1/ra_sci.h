/*
 * SCI 做异步串口 (UART).
 *
 * 一个通道一个 ra_sci_t 实例, 由调用方静态分配.
 * 发送是轮询的, 会占着 CPU 等发完; 接收可以选中断方式, 收到的字节由中断放进环形缓冲.
 * 想省掉每个字节一次的中断, 可以把 RXI 槽位交给 DTC 代劳 (ra_dtc.h).
 *
 * 芯片级驱动不加锁: 同一个通道被多个任务用的时候, 调用方自己保证互斥.
 * 波特率发生器的时钟是 PCLKB, 所以调用前要先 ra_clock_init().
 */
#ifndef RA_SCI_H
#define RA_SCI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "R7FA2L1AB.h"
#include "ra_status.h"

#define RA_SCI_RXBUF_SIZE 256 /* 每个通道的接收环形缓冲, 必须是 2 的幂 */

#define RA_SCI_CH_MAX 9

typedef struct ra_sci_t {
    R_SCI0_Type     *regs;
    uint32_t         actual_baud; /* 实际配出来的波特率 */
    uint8_t          ch;
    uint8_t          rx_buf[RA_SCI_RXBUF_SIZE];
    volatile uint16_t rx_head;    /* 中断往这边放 */
    volatile uint16_t rx_tail;    /* 任务从这边取 */
    volatile uint32_t rx_overrun; /* 环形缓冲满了, 丢掉的字节数 */
    volatile uint32_t rx_error;   /* 帧错误, 奇偶错误, 溢出错误的次数 */
    int8_t           irq_rxi;     /* ra_irq 分配的槽位, -1 表示没用中断收 */
    int8_t           irq_eri;
} ra_sci_t;

/*
 * 初始化成异步 8N1, 用片内波特率发生器.
 * rx_irq = true: 用中断接收, 字节进环形缓冲, 后面用 ra_sci_read() 取.
 * rx_irq = false: 不开接收中断, 用 ra_sci_read() 轮询着读.
 * 引脚复用不在这里做, 由板级先配好.
 */
ra_status_t ra_sci_init(ra_sci_t *sci, uint8_t ch, uint32_t baud, bool rx_irq);

/* 改波特率, 比如 Wi-Fi 模组要求换速率的时候. */
ra_status_t ra_sci_set_baud(ra_sci_t *sci, uint32_t baud);

/* 非阻塞: 从接收缓冲取走最多 len 个字节, 返回实际取到的个数. */
int ra_sci_read(ra_sci_t *sci, uint8_t *buf, size_t len);

/* 丢掉接收缓冲里已有的字节. */
void ra_sci_rx_clear(ra_sci_t *sci);

/* 轮询发送. timeout_ms 给 0 表示死等. 任何上下文都能调, 但中断里别发长数据. */
ra_status_t ra_sci_write(ra_sci_t *sci, const uint8_t *buf, size_t len, uint32_t timeout_ms);

/* 等最后一个字节真正移出引脚. RS-485 切方向之前必须调. */
ra_status_t ra_sci_flush(const ra_sci_t *sci, uint32_t timeout_ms);

#endif
