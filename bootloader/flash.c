#include "flash.h"
#include "firmware.h"
#include "ra_clock.h"
#include "R7FA2L1AB.h"

/* TRM 37.13. 擦写期间指令和常量都要留在 SRAM, 也不能进中断. */
#define RAMCODE __attribute__((section(".ramfunc"), noinline))
#define F R_FACI_LP
#define COMMIT_ADDRESS (APP_BASE + HEADER_OFFSET + offsetof(image_header_t, commit))
_Static_assert(RA_CLK_ICLK_HZ == 48000000u, "update FACI PCKA for new ICLK");

static RAMCODE void wait_cycles(uint32_t cycles)
{
    while (cycles--) __NOP();
}

static RAMCODE void set_mode(uint8_t mode)
{
    F->FPR = 0xa5;
    F->FPMCR = mode;
    F->FPMCR = (uint8_t)~mode;
    F->FPMCR = mode;
    (void)F->FPMCR;
}

static RAMCODE void reset_on_timeout(void)
{
    /* 还在 P/E 时不能回 Flash 取指. 下次复位会从暂存包重装. */
    SCB->AIRCR = (0x5fau << SCB_AIRCR_VECTKEY_Pos) | SCB_AIRCR_SYSRESETREQ_Msk;
    __DSB();
    for (;;) __NOP();
}

static RAMCODE bool command(uint8_t op)
{
    uint32_t timeout = 12000000u;
    F->FCR = 0x80u | op;
    while (!F->FSTATR1_b.FRDY) {
        if (!--timeout) reset_on_timeout();
    }
    F->FCR = op;
    F->FCR = 0;
    while (F->FSTATR1_b.FRDY) {
        if (!--timeout) reset_on_timeout();
    }
    if ((F->FSTATR2 & 0x37u) == 0) return true;
    F->FRESETR = 1;
    F->FRESETR = 0;
    return false;
}

static RAMCODE bool program(uint32_t addr, const uint32_t *words, unsigned count, bool erase)
{
    uint32_t saved = __get_PRIMASK();
    __disable_irq();
    F->PFBER = 0;
    /* RA2L1 用 MF4, 入口寄存器在 0x407effb0, 见 TRM 37.3.3. */
    F->FENTRYR_MF4 = 0xaa01;
    set_mode(0x02);
    wait_cycles(48 * 3);
    F->FISR_b.PCKA = 0x27; /* 48 MHz, TRM 表 37.4 */
    F->FASR = 0;
    bool ok = F->FENTRYR_MF4 == 1;
    if (ok && erase) {
        uint32_t end = addr + BLOCK_SIZE - 1;
        F->FSARH = addr >> 16;
        F->FSARL = addr;
        F->FEARH = end >> 16;
        F->FEARL = end;
        ok = command(4);
    }
    for (unsigned i = 0; ok && i < count; ++i, addr += 4) {
        uint32_t word = words[i];
        /* 擦除后同一地址不能写两次. 提交字等整包回读通过后再写. */
        if (word == UINT32_MAX || (erase && addr == COMMIT_ADDRESS)) continue;
        F->FSARH = addr >> 16;
        F->FSARL = addr;
        F->FWBL0 = word & 0xffffu;
        F->FWBH0 = word >> 16;
        ok = command(1);
    }
    set_mode(0x08);
    wait_cycles(48 * 16);
    F->FENTRYR_MF4 = 0xaa00;
    uint32_t timeout = 10000;
    while (F->FENTRYR_MF4) {
        if (!--timeout) reset_on_timeout();
    }
    F->PFBER = 1;
    __DSB();
    __ISB();
    __set_PRIMASK(saved);
    return ok;
}

bool flash_replace_block(uint32_t address, const uint32_t *data)
{
    if (address < APP_BASE || address > APP_LIMIT - BLOCK_SIZE || address % BLOCK_SIZE ||
        (uintptr_t)data < 0x20000000u || (uintptr_t)data > 0x20008000u - BLOCK_SIZE ||
        (uintptr_t)data % 4u) return false;
    return program(address, data, BLOCK_SIZE / 4, true);
}

bool flash_commit(void)
{
    uint32_t word = COMMIT_WORD;
    return APP_HEADER->commit == UINT32_MAX && program(COMMIT_ADDRESS, &word, 1, false) &&
           APP_HEADER->commit == COMMIT_WORD;
}
