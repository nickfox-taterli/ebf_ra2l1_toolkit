#ifndef STAGE_H
#define STAGE_H
#include "firmware.h"
#include "sfud.h"

/* Boot 和 APP 分开适配同一份 SFUD. */
const sfud_flash *stage_device(void);
#ifndef BOOTLOADER
void stage_disconnect(void);
bool stage_reconnect(void);
#endif
bool stage_read(uint32_t offset, void *data, size_t length);
bool stage_write(uint32_t offset, const uint8_t *data, size_t length);
#endif
