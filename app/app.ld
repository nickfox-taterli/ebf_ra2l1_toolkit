/* 48 个向量后面紧跟 64 字节镜像头, 打包时填好. */
MEMORY
{
    FLASH_GAP  (rx) : ORIGIN = 0x6000, LENGTH = 0xc0
    HEADER     (r)  : ORIGIN = 0x60c0, LENGTH = 0x40
    FLASH      (rx) : ORIGIN = 0x6100, LENGTH = 0x40000 - 0x6100
    DATA_FLASH (r)  : ORIGIN = 0x40100400, LENGTH = 0x1c00
}
SECTIONS
{
    .manifest : { KEEP(*(.manifest)) } > HEADER
}
INCLUDE fsp.ld
ASSERT(SIZEOF(.manifest) == 64 && SIZEOF(.vectors) == 192, "bad image layout")

/* 先让链接器安顿好向量表, 静态对象和 MSP, 剩下的连续 RAM 全给 heap_4.
 * RAM 区本身已扣除末尾的 16 字节复位邮箱. */
SECTIONS
{
    .freertos_heap (NOLOAD) :
    {
        . = ALIGN(8);
        ucHeap = .;
        . = ORIGIN(RAM) + LENGTH(RAM);
        __heap_end = .;
    } > RAM
}
__heap_bytes = __heap_end - ucHeap;
ASSERT(SIZEOF(.data_flash) == 0, "APP data flash is reserved for rule slots")
ASSERT(__heap_bytes >= 8192, "not enough RAM for FreeRTOS startup")
