/*
 * 引脚复用和 GPIO.
 *
 * 一个引脚的所有属性 (方向, 上下拉, 复用功能) 都在它自己的 PmnPFS 寄存器里, 写之前要先过 PWPR 的写保护.
 * ra_pin_cfg() 把这一套包起来: 一次调用配好一个脚.
 *
 * 读写电平走 PCNTR 寄存器, 不需要解锁, 任何上下文都能调 (包括中断).
 */
#ifndef RA_GPIO_H
#define RA_GPIO_H

#include <stdbool.h>
#include <stdint.h>

#include "ra_status.h"

/* 引脚编号: 高 4 位是口号, 低 4 位是脚号. 比如 RA_PIN(4, 5) 就是 P405. */
#define RA_PIN(port, bit) ((uint8_t)(((port) << 4) | (bit)))
#define RA_PIN_PORT(pin)  ((uint8_t)((pin) >> 4))
#define RA_PIN_BIT(pin)   ((uint8_t)((pin) & 0x0F))

/*
 * 外设功能选择码 (PmnPFS.PSEL), 来自 TRM 17.3 各端口表.
 * SCI 占两组码, 每个引脚要单独查表. 比如 TXD0_A 用 00100b, TXD9_A 用 00101b.
 * 配错了引脚不会切到串口, 表现为收发全无.
 */
#define RA_PSEL_GPIO   0x00u /* 当普通 GPIO */
#define RA_PSEL_AGT    0x01u
#define RA_PSEL_GPT    0x03u
#define RA_PSEL_SCI_A  0x04u
#define RA_PSEL_SCI_C  0x05u
#define RA_PSEL_SPI    0x06u
#define RA_PSEL_IIC    0x07u
#define RA_PSEL_CAN    0x10u

typedef struct {
    uint8_t pin;             /* RA_PIN(port, bit) */
    uint8_t psel;            /* RA_PSEL_xxx */
    bool    dir_out;         /* true 输出, false 输入 */
    bool    level;           /* 配成输出时的初始电平 */
    bool    pull_up;         /* 输入时开内部上拉 */
    bool    open_drain;      /* 输出开漏 */
    bool    analog;          /* 模拟输入脚 (ASEL), 比如 ADC 通道 */
    bool    irq_input;       /* 当 IRQn 中断输入脚 (ISEL) */
} ra_pin_cfg_t;

/*
 * 配置一个引脚. psel 给 RA_PSEL_GPIO 就是普通 IO, 给别的就是切到对应外设功能.
 * 任何上下文都能调, 内部会短暂关中断, 防止几个任务同时改写保护寄存器.
 */
ra_status_t ra_pin_cfg(const ra_pin_cfg_t *cfg);

/* 输出高/低. */
void ra_pin_write(uint8_t pin, bool level);
/* 读引脚电平. */
bool ra_pin_read(uint8_t pin);

#endif
