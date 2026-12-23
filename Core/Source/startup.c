/*******************************************************************************
 * 文件名: startup.c
 * 描述: RA2L1微控制器启动文件
 * 功能: 向量表,复位处理程序
 * 芯片: Renesas R7FA2L1AB (ARM Cortex-M23)
 *
 * 复位 -> C运行时初始化 (.data/.bss) -> main
 * 时钟配置不在这里, 在 BSP 的 ra_clock_init() 里, 由两边各自的 main() 调用.
 ******************************************************************************/

#include <stdint.h>
#include "R7FA2L1AB.h"

#include "ra_irq.h"

/* 异常处理函数指针类型定义 */
typedef void (* exc_ptr_t)(void);

/* 函数声明 */
void Reset_Handler(void);    /* 复位处理函数 */
void Default_Handler(void);  /* 默认中断处理函数 */
int main(void);             /* 主函数 */

/*******************************************************************************
 * 函数名: Default_Handler
 * 描述: 默认中断处理函数
 * 功能: 没接上的中断或者没用到的异常会跑到这里. 关中断后原地断点死循环,
 *       接着调试器会停在断点上, 不接调试器就是停住不再响应
 ******************************************************************************/
void Default_Handler(void) {
    __disable_irq();
    for (;;) {
        __BKPT(0); /* 触发断点,用于调试中断异常 */
    }
}

/* Boot 的串口收包和 SFUD 都跑在主栈上. APP 启动调度器后只有中断用主栈. */
#ifdef BOOTLOADER
#define MAIN_STACK_SIZE 2048
#else
#define MAIN_STACK_SIZE 1024
#endif
uint8_t g_main_stack[MAIN_STACK_SIZE] __attribute__((section(".main_stack"), aligned(8)));

/*******************************************************************************
 * 弱引用属性宏定义
 * 说明: 将系统异常处理函数定义为弱引用,默认指向Default_Handler
 *       用户可以定义同名函数来覆盖默认行为
 *       (FreeRTOS 的移植层提供了 SVC_Handler / PendSV_Handler / SysTick_Handler)
 ******************************************************************************/
#define WEAK_REF_ATTRIBUTE    __attribute__((weak, alias("Default_Handler")))

/*******************************************************************************
 * 系统异常处理函数声明
 ******************************************************************************/
void NMI_Handler(void);                /* 不可屏蔽中断(NMI)处理函数,由BSP处理 */
void HardFault_Handler(void) WEAK_REF_ATTRIBUTE;   /* 硬件故障处理函数 */
void MemManage_Handler(void) WEAK_REF_ATTRIBUTE;   /* 内存管理故障处理函数 */
void BusFault_Handler(void) WEAK_REF_ATTRIBUTE;    /* 总线故障处理函数 */
void UsageFault_Handler(void) WEAK_REF_ATTRIBUTE;  /* 用法故障处理函数 */
void SecureFault_Handler(void) WEAK_REF_ATTRIBUTE; /* 安全故障处理函数 */
void SVC_Handler(void) WEAK_REF_ATTRIBUTE;        /* 系统服务调用处理函数 */
void DebugMon_Handler(void) WEAK_REF_ATTRIBUTE;    /* 调试监控处理函数 */
void PendSV_Handler(void) WEAK_REF_ATTRIBUTE;      /* 可挂起系统调用处理函数 */
void SysTick_Handler(void) WEAK_REF_ATTRIBUTE;     /* 系统滴答定时器处理函数 */

/*******************************************************************************
 * 函数名: NMI_Handler
 * 描述: 不可屏蔽中断(NMI)处理函数
 * 功能: 读取NMI源,清除NMI标志
 ******************************************************************************/
void NMI_Handler (void)
{
    uint16_t nmier = R_ICU->NMIER;      /* 读取NMI使能寄存器 */
    uint16_t nmisr = R_ICU->NMISR & nmier; /* 只处理已使能的 NMI 源 */
    R_ICU->NMICLR = nmisr;              /* 清除NMI标志 */
}

/*******************************************************************************
 * 固定中断向量表
 * 描述: ARM Cortex-M核心异常向量表,共16个条目
 ******************************************************************************/
__attribute__((used)) const exc_ptr_t __VectorsFixed[16] __attribute__((section(".fixed_vectors"))) __attribute__((__used__))=
{
    (exc_ptr_t) (g_main_stack + sizeof(g_main_stack)),                    /* [0] 初始栈指针,指向栈顶 */
    Reset_Handler,                                             /* [1] 复位处理函数 */
    NMI_Handler,                                               /* [2] NMI处理函数 */
    HardFault_Handler,                                         /* [3] 硬件故障处理函数 */
    MemManage_Handler,                                         /* [4] MPU故障处理函数 */
    BusFault_Handler,                                          /* [5] 总线故障处理函数 */
    UsageFault_Handler,                                        /* [6] 用法故障处理函数 */
    SecureFault_Handler,                                       /* [7] 安全故障处理函数 */
    0,                                                         /* [8] 保留 */
    0,                                                         /* [9] 保留 */
    0,                                                         /* [10] 保留 */
    SVC_Handler,                                               /* [11] SVCall处理函数 */
    DebugMon_Handler,                                          /* [12] Debug Monitor处理函数 */
    0,                                                         /* [13] 保留 */
    PendSV_Handler,                                            /* [14] PendSV处理函数 */
    SysTick_Handler,                                           /* [15] 系统滴答定时器处理函数 */
};

/*******************************************************************************
 * 外部中断向量表
 * 描述: 32 个 IRQ 槽位, 全部指向 ra_irq.c 里的跳板函数, 由 ra_irq_dispatch() 统一分发.
 *       哪个槽位接哪个外设事件是软件在运行时配的 (ra_irq_attach()), 所以这里不用再改.
 ******************************************************************************/
#define RA_IRQ_DECL(n) void IRQ##n##_Handler(void);
#define RA_IRQ_VEC(n)  [n] = IRQ##n##_Handler,

RA_IRQ_LIST(RA_IRQ_DECL)

__attribute__((used)) const exc_ptr_t __VectorsApplication[32] __attribute__((section(".application_vectors"))) = {
    RA_IRQ_LIST(RA_IRQ_VEC)
};

/*******************************************************************************
 * 链接器符号声明
 * 描述: 由链接脚本定义的段地址符号,用于数据初始化
 ******************************************************************************/
extern uint32_t __sidata, __sdata, __edata;    /* 数据段: Flash起始地址, RAM起始地址, RAM结束地址 */
extern uint32_t __sbss,   __ebss;              /* BSS段: RAM起始地址, RAM结束地址 */
extern uint32_t __ramfunc_load_start__, __ramfunc_start__, __ramfunc_end__; /* RAM函数段 */

/*******************************************************************************
 * 函数名: Reset_Handler
 * 描述: 复位处理函数,系统启动后首先执行
 * 功能: 定位向量表, 初始化 .data/.bss, 然后进 main()
 ******************************************************************************/
void Reset_Handler (void)
{
    uint32_t *p, *q, *r;

    /* ==================== 向量表配置 ==================== */
    /* 使用链接脚本指定的向量表 */
    SCB->VTOR = (uint32_t)&__VectorsFixed;
    __DSB();
    __ISB();

    /* ==================== 数据段初始化 ==================== */
    /* 从Flash复制初始化数据到RAM */
    for (p = &__sidata, q = &__sdata; q < &__edata; ) {
        *q++ = *p++;
    }

    /* 从Flash复制RAM函数代码到RAM */
    for (p = &__ramfunc_load_start__, q = &__ramfunc_start__; q < &__ramfunc_end__; ) {
        *q++ = *p++;
    }

    /* 清零BSS段(未初始化的全局变量) */
    for (r = &__sbss; r < &__ebss; ) {
        *r++ = 0;
    }

    /* ==================== 跳转到主函数 ==================== */
    main(); /* 跳转到用户主函数 */

    /* ==================== 无限循环 ==================== */
    while (1)
    {
        /* 如果main函数返回,进入无限循环 */
        /* 正常情况下main函数不应返回 */
    }
}
