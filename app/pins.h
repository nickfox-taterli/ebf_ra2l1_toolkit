#ifndef APP_PINS_H
#define APP_PINS_H

#include <stdint.h>
#include <stdbool.h>

enum {
    PINS_LIST = 0x50,
    PINS_SET,
};

/* 新外设按端口号借脚, 只接受排针表里未占用的输入. 固定接线不在可借列表. */
enum { PIN_BUS = 7, PIN_PWM, PIN_DAC, PIN_SCOPE, PIN_OD_LOW, PIN_OD_RELEASE };
bool pins_gpio_mode(unsigned mode, unsigned ms);
bool pins_take(uint8_t pin, uint8_t owner);
void pins_give(uint8_t pin, uint8_t owner);
int pins_index(uint8_t pin);

/* 把选中的两脚交给串口, 返回 SCI 通道号. 占用时返回负数. */
enum { TTL_ROUTE_COUNT = 8 };
int pins_ttl_channel(unsigned route);
int pins_ttl(unsigned route, bool enable, bool tx, bool rx);
uint8_t pins_command(unsigned cmd, const uint8_t *data, unsigned n, uint8_t *out, unsigned *size);

#endif
