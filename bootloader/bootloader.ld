/* 头 12 个擦除块归 Boot, 选项字节只放这里. */
MEMORY
{
    FLASH_GAP             (rx) : ORIGIN = 0x00000000, LENGTH = 0x400
    OPTION_SETTING_OFS0   (r)  : ORIGIN = 0x00000400, LENGTH = 4
    OPTION_SETTING_OFS1   (r)  : ORIGIN = 0x00000404, LENGTH = 4
    OPTION_SETTING_SECMPU (r)  : ORIGIN = 0x00000408, LENGTH = 0x34
    FLASH                 (rx) : ORIGIN = 0x00000440, LENGTH = 0x6000 - 0x440
    DATA_FLASH            (r)  : ORIGIN = 0x40100000, LENGTH = 0x400
}
SECTIONS
{
    .ofs0   : { KEEP(*(.option_setting_ofs0)) } > OPTION_SETTING_OFS0
    .ofs1   : { KEEP(*(.option_setting_ofs1)) } > OPTION_SETTING_OFS1
    .secmpu : { KEEP(*(.option_setting_secmpu)) } > OPTION_SETTING_SECMPU
}
INCLUDE fsp.ld
ASSERT(SIZEOF(.ofs0) == 4 && SIZEOF(.ofs1) == 4, "missing OFS")
