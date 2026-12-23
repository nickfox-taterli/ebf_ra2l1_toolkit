#ifndef APP_MEMORY_H
#define APP_MEMORY_H

#include <stddef.h>
#include <stdint.h>

/* 只在 APP 任务里申请和归还, 中断只用已经分好的缓冲. */
void *app_buffer_alloc(size_t bytes);
void app_buffer_free(void *buffer);

/* 把当前用量写进协议应答, 返回写入的字节数. */
unsigned app_memory_read(uint8_t *out, unsigned extended);

#endif
