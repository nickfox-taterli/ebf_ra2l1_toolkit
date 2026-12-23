#ifndef BOOT_CMAC_H
#define BOOT_CMAC_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* 只用一个 AES 引擎. 从 begin 到 finish 之间不能交给其它调用者. */
bool cmac_begin(void);
bool cmac_update(const uint8_t *data, size_t length);
bool cmac_finish(const uint8_t expected[16]);
void cmac_close(void);
#endif
