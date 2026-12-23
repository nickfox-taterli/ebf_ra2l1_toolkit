/*
 * DTC (Data Transfer Controller): 由中断事件触发的搬运工.
 *
 * DTC 干的事: 某个外设事件来了 (串口收到一个字节, 定时器溢出, ...), 不用 CPU 出面,
 * 它按事先写好的"传输信息"自己搬一个数据单元. 整个过程 CPU 可以一下都不出手,
 * 搬够数了才被打断一次.
 *
 * 几个概念, 对应手册第 15 章 (TRM R01UH0853EJ0170):
 *   - 向量号 = IRQ 槽位号. 事件接在第 n 个 IELSR 上, DTC 就用第 n 号向量 (15.3)
 *   - 向量表: 基址写在 DTCVBR 里 (要 1 KB 对齐), 第 n 项是第 n 号传输信息的首地址 (15.3.1 图 15.2)
 *   - 传输信息: 16 字节, 是 DTC 内部 MRA/MRB/SAR/DAR/CRA/CRB 六个寄存器在 SRAM 里的影子.
 *     每次传输前读进来, 传完再写回去, 写回后就能从 SRAM 看进度 (15.2, 图 15.3)
 *   - DTCE: IELSRn 里的一位. 置 1 这个槽位的事件交给 DTC, 清 0 交回 CPU (12.2.6)
 *
 * 用法三步, 对应手册表 15.9 的设置步骤:
 *   1. irq = ra_irq_attach(ev, cb, ctx, prio);   先把事件接到一个槽位上
 *   2. ra_dtc_setup(irq, info, &xfer, 1);         写传输信息, 填向量表
 *   3. ra_dtc_enable(irq);                        置 DTCE, 之后事件先交给 DTC
 * 然后去打开外设自己的中断使能 (比如 SCI 的 SCR.RIE/TIE), 事件一来 DTC 就开工.
 *
 * 中断怎么走 (MRB.DISEL = 0, 最常用的配法):
 *   - 没传够数: 每次传输 DTC 自己把 IR 标志清掉, CPU 完全不知道
 *   - 传够数了: 硬件自动把 DTCE 清 0, 同时打断 CPU 一次, 槽位上的回调在这时才被调.
 *     所以回调里处理的是"整轮传完", 不是"来了一个数据"
 *   - 重复模式例外: 计数永远到不了 0, DISEL = 0 时 CPU 一次都不会被打断 (图 15.4)
 *
 * 传完一轮想再来一轮: ra_dtc_setup() + ra_dtc_enable() 再来一遍 (DTCE 已经被硬件清了).
 *
 * 芯片级驱动, 不加锁, 不依赖 FreeRTOS. 同一个槽位别在两个上下文里同时 setup/enable.
 * 跑在任务上下文里调, 不要在中断里 setup.
 */
#ifndef RA_DTC_H
#define RA_DTC_H

#include <stdbool.h>
#include <stdint.h>

#include "ra_irq.h"
#include "ra_status.h"

/* 这颗芯片的 SRAM 范围. 传输信息必须放在这里面, DTC 要往回写 */
#define RA_DTC_SRAM_BASE 0x20000000UL
#define RA_DTC_SRAM_SIZE 0x00008000UL

/*
 * 传输信息, 16 字节. 字段顺序和位置不能动: DTC 按固定地址读它 (手册 15.2, 图 15.3).
 * 由调用方分配, 必须在 SRAM 里, 而且 4 字节对齐 (15.10.1), 用 static 定义最省事.
 * 链式传输要连续放几份, 定义成数组就行.
 */
typedef struct {
    uint16_t    reserved; /* +0  保留, 写 0 */
    uint8_t     mrb;      /* +2  模式寄存器 B: 链式, 中断时机, 目的地址走法 */
    uint8_t     mra;      /* +3  模式寄存器 A: 传输模式, 数据宽度, 源地址走法 */
    const void *volatile src; /* +4  SAR 源地址, 下面四个字段都会被硬件写回 */
    void       *volatile dst; /* +8  DAR 目的地址 */
    volatile uint16_t crb;    /* +12 块模式下是块计数, 其它模式不用 */
    volatile uint16_t cra;    /* +14 普通模式用整个 16 位, 重复/块模式高 8 位是初值 */
} ra_dtc_info_t;

/* 传输模式 (MRA.MD) */
typedef enum {
    RA_DTC_MODE_NORMAL = 0, /* 普通传输: 触发一次搬一个单元, 搬够计数就停 (15.4.3) */
    RA_DTC_MODE_REPEAT = 1, /* 重复传输: 搬够次数后地址和计数回到初值, 接着搬, 永不停止 (15.4.4) */
    RA_DTC_MODE_BLOCK  = 2, /* 块传输: 触发一次搬一整块 (15.4.5) */
} ra_dtc_mode_t;

/* 数据单元大小 (MRA.SZ). 值就是寄存器里的编码 */
typedef enum {
    RA_DTC_SIZE_BYTE     = 0, /* 8 位 */
    RA_DTC_SIZE_HALFWORD = 1, /* 16 位, 地址要 2 对齐 */
    RA_DTC_SIZE_WORD     = 2, /* 32 位, 地址要 4 对齐 */
} ra_dtc_size_t;

/* 地址走法 (MRA.SM / MRB.DM). 值就是寄存器里的编码 */
typedef enum {
    RA_DTC_ADDR_FIXED = 0, /* 不动. 外设寄存器用它, 比如 RDR/TDR */
    RA_DTC_ADDR_INC   = 2, /* 每搬一个加 1/2/4. 内存缓冲区用它 */
    RA_DTC_ADDR_DEC   = 3, /* 每搬一个减 1/2/4 */
} ra_dtc_addr_t;

/*
 * 一级传输的参数. 链式传输就是几份 ra_dtc_xfer_t 排成一串, 一次触发按顺序各做一级.
 * 用指定初始化器填, 没用到的留 0:
 *   ra_dtc_xfer_t x = {
 *       .mode = RA_DTC_MODE_NORMAL, .size = RA_DTC_SIZE_BYTE,
 *       .src_addr = RA_DTC_ADDR_FIXED, .dst_addr = RA_DTC_ADDR_INC,
 *       .src = &R_SCI1->RDR, .dst = buf, .count = 64,
 *   };
 * 千万别定义了不初始化再一个字段一个字段赋: 没赋到的是栈上的垃圾, irq_each (DISEL) 随机为 1 的话
 * 每搬一个单元 CPU 都被打断一次, 表面上看就像 DTC 没生效. 上板踩过.
 */
typedef struct {
    ra_dtc_mode_t mode;
    ra_dtc_size_t size;
    ra_dtc_addr_t src_addr;       /* 源地址怎么走 */
    ra_dtc_addr_t dst_addr;       /* 目的地址怎么走 */
    bool          src_is_repeat;  /* 重复/块模式: true = 源这一头是重复区/块区, false = 目的这一头 (MRB.DTS) */
    const void   *src;
    void         *dst;
    uint16_t      count;      /* 传输次数, 0 表示最大值: 普通 65536, 重复 256, 块模式是块数 65536 */
    uint16_t      block_size; /* 只在块模式用: 一块有几个数据单元, 1 到 256, 0 表示 256 */
    bool          irq_each;   /* true = 每搬一次都打断 CPU (MRB.DISEL). 这时回调别调 ra_irq_clear(), 手册禁止在 DTCE = 1 时清 IR */
    bool          chain_next; /* 还有下一级就要填 true (MRB.CHNE), 最后一级会被强制清 0 */
    bool          chain_on_last; /* chain_next 时才看: true = 只在本级计数到头时才链到下一级 (MRB.CHNS), false = 每次触发都链 */
} ra_dtc_xfer_t;

/*
 * DTC 总开关: 放开模块时钟 (MSTPCRA22), 填向量表基址, DTCST 置 1.
 * 要在 ra_clock_init() 之后调一次. 失败时检查向量表对齐和 DTCVBR 读回值.
 */
ra_status_t ra_dtc_init(void);

/*
 * 给槽位 irq 配一条传输, 就是表 15.9 的第 1 到 4 步.
 *   info:   传输信息, 调用方在 SRAM 里分配, 能放 stages 份, 4 字节对齐
 *   xfer:   stages 份传输参数
 *   stages: 1 = 单级传输; 大于 1 是链式传输, 第 n 级的传输信息必须紧跟在第 n-1 级后面
 * 这个槽位正在传的时候不要调 (DTC 这时还在用它内部那份寄存器).
 */
ra_status_t ra_dtc_setup(int irq, ra_dtc_info_t *info, const ra_dtc_xfer_t *xfer, uint8_t stages);

/* 置 DTCE, 这个槽位的事件从此先交给 DTC. 没配传输信息或者没接事件会报错. */
ra_status_t ra_dtc_enable(int irq);

/* 先停触发源, 再清 DTCE. 等当前这次搬完, 保留向量和进度. */
void ra_dtc_disable(int irq);

/* 传输信息或缓冲区要回收时用. 停传输并清掉向量, 下次要重新 setup. */
void ra_dtc_release(int irq);

/* 这个槽位现在是不是归 DTC 管. 普通模式一轮传完硬件会自己清掉, 可以用它判断传完没有. */
bool ra_dtc_is_enabled(int irq);

/*
 * 还剩多少没传. 直接读 SRAM 里的传输信息, 那份是 DTC 每传一次写回来的最新进度.
 * 普通模式是还剩几个数据单元 (CRA), 块模式是还剩几块 (CRB), 这两种传完是 0;
 * 重复模式重装为 0 时表示还剩 256. 普通/块模式的 65536 初值也编码为 0, 要结合 DTCE 判断.
 */
uint16_t ra_dtc_remaining(const ra_dtc_info_t *info);

#endif
