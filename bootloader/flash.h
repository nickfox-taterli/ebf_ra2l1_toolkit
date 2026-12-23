#ifndef BOOT_FLASH_H
#define BOOT_FLASH_H
#include <stdint.h>
#include <stdbool.h>
/* 只允许改 APP 的完整擦除块. 数据源必须在 SRAM 中. */
bool flash_replace_block(uint32_t address, const uint32_t *data);
bool flash_commit(void);
#endif
