/* 最后 16 字节给 APP 和 Boot 传一次性复位请求. */
MEMORY
{
    RAM (rwx) : ORIGIN = 0x20000000, LENGTH = 0x7ff0
    MAILBOX (rw) : ORIGIN = 0x20007ff0, LENGTH = 16
}

ENTRY(Reset_Handler)
GROUP(libgcc.a libc.a libm.a)

/* ======================================================== */
SECTIONS
{
    .mailbox (NOLOAD) : { KEEP(*(.mailbox)) } > MAILBOX

    /* -------- Vector Table -------- */
    .vectors :
    {
        . = ALIGN(4);
        KEEP(*(.fixed_vectors))
        KEEP(*(.application_vectors))
    } > FLASH_GAP

    .ARM.extab : { *(.ARM.extab* .gnu.linkonce.armextab.*) } > FLASH

    .ARM.exidx :
    {
      __exidx_start = .;
      *(.ARM.exidx* .gnu.linkonce.armexidx.*)
      __exidx_end = .;
    } > FLASH

    /* -------- Code / ROData in FLASH -------- */
    .text :
    {
        . = ALIGN(4);
        _stext = .;

        *(.text.Reset_Handler)
        *(.text*)
        *(.rodata*)
        *(.flash*) *(.flash_code*)
        KEEP(*(.version))

        . = ALIGN(4);
        _etext = .;
    } > FLASH

    /* C++ init/fini */
    .preinit_array :
    {
        PROVIDE(__preinit_array_start = .);
        KEEP(*(.preinit_array))
        PROVIDE(__preinit_array_end = .);
    } > FLASH

    .init_array :
    {
        PROVIDE(__init_array_start = .);
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        PROVIDE(__init_array_end = .);
    } > FLASH

    .fini_array :
    {
        PROVIDE(__fini_array_start = .);
        KEEP(*(SORT(.fini_array.*)))
        KEEP(*(.fini_array))
        PROVIDE(__fini_array_end = .);
    } > FLASH

    /* ========= DTC 向量表 =========
     * DTC 要求向量表基址低 10 位为 0 (TRM 15.2.8 DTCVBR), 也就是 1 KB 对齐.
     * 放在 RAM 最前面正好天然对齐, 一个字节都不用填. NOLOAD: 不用初始化, ra_dtc_init() 运行时填.
     */
    .dtc_vectors (NOLOAD) :
    {
        . = ALIGN(1024);
        KEEP(*(.dtc_vectors))
    } > RAM

    /* Flash 擦写时要从 RAM 取指, 启动代码负责复制. */
    .ramfunc :
    {
        . = ALIGN(4);
        __ramfunc_start__ = .;
        /* 也收进编译器派生的子段. */
        KEEP(*(.ramfunc))              /* __attribute__((section(".ramfunc"))) */
        KEEP(*(.ramfunc.*))
        KEEP(*(.text.ramfunc*))        /* 偶尔编译器会产生这种前缀 */
        KEEP(*(.rodata.ramfunc*))
        KEEP(*(.data.ramfunc*))
        . = ALIGN(4);
        __ramfunc_end__ = .;
    } > RAM AT> FLASH
    __ramfunc_load_start__ = LOADADDR(.ramfunc);
    __ramfunc_size__       = __ramfunc_end__ - __ramfunc_start__;

    /* -------- .data in RAM (load in FLASH) -------- */
    .data :
    {
        . = ALIGN(4);
        __sdata = .;
        *(.data*)
        *(.ram_from_flash*)
        . = ALIGN(4);
        __edata = .;
    } > RAM AT> FLASH
    PROVIDE(__sidata = LOADADDR(.data));

    /* .bss 在启动时清零. NOLOAD 只控制装载镜像. */
    .bss (NOLOAD) : AT(ADDR(.bss))
    {
        . = ALIGN(4);
        __sbss = .;
        *(.bss*) *(COMMON)
        *(.ramvar*)
        . = ALIGN(8);
        __ebss = .;
    } > RAM

    /* 不复制也不清零. 冷启动时内容不可信. */
    .noinit (NOLOAD) : AT(ADDR(.noinit))
    {
        . = ALIGN(4);
        *(.noinit .noinit.* .ram_noload*)
        . = ALIGN(4);
    } > RAM

    /* 复位时已经在用主栈了, 清 .bss 时要跳过它. */
    .stack (NOLOAD) : AT(ADDR(.stack))
    {
        . = ALIGN(8);
        KEEP(*(.main_stack))
    } > RAM

    /* -------- Data Flash -------- */
    .data_flash (NOLOAD) :
    {
        *(.data_flash*)
        *(.data_flash_code*)
        *(.data_flash_noinit*)
    } > DATA_FLASH

    _end = ADDR(.stack) + SIZEOF(.stack); PROVIDE(end = _end);
}

PROVIDE(_sstack = g_main_stack);
PROVIDE(_estack = ADDR(.stack) + SIZEOF(.stack));
