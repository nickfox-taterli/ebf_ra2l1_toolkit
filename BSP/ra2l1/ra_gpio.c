#include "ra_gpio.h"

#include <stddef.h>

#include "R7FA2L1AB.h"

/* PmnPFS 的位定义, 见 TRM 17.2.5. */
#define PFS_PODR       (1UL << 0)
#define PFS_PDR        (1UL << 2)
#define PFS_PCR        (1UL << 4)
#define PFS_NCODR      (1UL << 6)
#define PFS_ISEL       (1UL << 14)
#define PFS_ASEL       (1UL << 15)
#define PFS_PMR        (1UL << 16)
#define PFS_PSEL_SHIFT 24

#define PORTS_MAX 10

static R_PORT0_Type *const s_port[PORTS_MAX] = {
    R_PORT0, R_PORT1, R_PORT2, R_PORT3, R_PORT4,
    R_PORT5, R_PORT6, R_PORT7, R_PORT8, R_PORT9,
};

static bool pin_ok(uint8_t pin)
{
    return (RA_PIN_PORT(pin) < PORTS_MAX) && (RA_PIN_BIT(pin) < 16);
}

static R_PORT0_Type *port_of(uint8_t pin)
{
    return s_port[RA_PIN_PORT(pin)];
}

static volatile uint32_t *pfs_of(uint8_t pin)
{
    return &R_PFS->PORT[RA_PIN_PORT(pin)].PIN[RA_PIN_BIT(pin)].PmnPFS;
}

/*
 * 在关中断的保护下改一个 PmnPFS: 清掉 clear 里的位, 或上 set 里的位.
 * 关中断是为了不让两个任务交错开关写保护, 时间很短.
 */
static void pfs_modify(uint8_t pin, uint32_t clear, uint32_t set)
{
    volatile uint32_t *pfs = pfs_of(pin);
    uint32_t primask = __get_PRIMASK();

    __disable_irq();
    R_PMISC->PWPR = 0;          /* 先放开 PFSWE 的写保护 */
    R_PMISC->PWPR = (1UL << 6); /* PFSWE = 1 */
    *pfs = (*pfs & ~clear) | set;
    R_PMISC->PWPR = 0;
    R_PMISC->PWPR = (1UL << 7); /* B0WI = 1, PFSWE 回到 0 */
    if (primask == 0UL) {
        __enable_irq();
    }
}

ra_status_t ra_pin_cfg(const ra_pin_cfg_t *cfg)
{
    uint32_t val;

    if ((cfg == NULL) || !pin_ok(cfg->pin)) {
        return RA_ERR_PARAM;
    }

    /* 从一张白纸开始配, 没提到的位都写 0 (保留位手册要求写 0). */
    val = (uint32_t)(cfg->psel & 0x1F) << PFS_PSEL_SHIFT;
    if (cfg->dir_out) {
        val |= PFS_PDR;
        if (cfg->level) {
            val |= PFS_PODR;
        }
    } else if (cfg->pull_up) {
        val |= PFS_PCR; /* 输出脚开上拉没意义, 只有输入才开 */
    }
    if (cfg->open_drain) {
        /*
         * 开漏不受方向限制: IIC 的 SCL/SDA 是输入方向 (PDR=0), 但输出必须是开漏,
         * 否则两个从机同时拉低会短路. 输入方向时把输出设成释放 (PODR=1).
         */
        val |= PFS_NCODR;
        if (!cfg->dir_out) {
            val |= PFS_PODR;
        }
    }
    if (cfg->irq_input) {
        val |= PFS_ISEL;
    }
    if (cfg->analog) {
        /* 模拟脚手册要求: 普通口功能, 关上拉, 输入方向 */
        val = (val & ~(PFS_PCR | PFS_PDR)) | PFS_ASEL;
    } else if (cfg->psel != RA_PSEL_GPIO) {
        val |= PFS_PMR;
    }

    /* 方向和数据一次写入, 输出脚不会出现毛刺. */
    pfs_modify(cfg->pin, 0xFFFFFFFFUL, val);
    return RA_OK;
}

void ra_pin_write(uint8_t pin, bool level)
{
    if (!pin_ok(pin)) {
        return;
    }
    if (level) {
        port_of(pin)->PCNTR3 = 1UL << RA_PIN_BIT(pin);        /* POSR: 置 1 */
    } else {
        port_of(pin)->PCNTR3 = 1UL << (RA_PIN_BIT(pin) + 16); /* PORR: 清 0 */
    }
}

bool ra_pin_read(uint8_t pin)
{
    if (!pin_ok(pin)) {
        return false;
    }
    return (port_of(pin)->PCNTR2 & (1UL << RA_PIN_BIT(pin))) != 0UL; /* PIDR: 引脚实际电平 */
}
