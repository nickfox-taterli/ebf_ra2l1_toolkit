#ifndef APP_RS485_H
#define APP_RS485_H
#include <stdint.h>

enum {
    RS_OPEN = 0x30,
    RS_CLOSE,
    RS_STATUS,
    RS_READ,
    RS_SEND,
    RS_EVERY,
    RS_CANCEL,
    TTL_OPEN = 0x40,
    TTL_CANCEL = TTL_OPEN + (RS_CANCEL - RS_OPEN),
    TTL_SELECT, /* 接线号 + 原命令 + 载荷 */
    SERIAL_LIST,
};

void rs485_init(void);
void rs485_poll(void);
unsigned rs485_buffer_bytes(void);
unsigned ttl_buffer_bytes(void);
uint8_t rs485_command(unsigned cmd, const uint8_t *data, unsigned n, uint8_t *out, unsigned *size);
#endif
