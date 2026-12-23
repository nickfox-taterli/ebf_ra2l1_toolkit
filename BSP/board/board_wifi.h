#ifndef BOARD_WIFI_H
#define BOARD_WIFI_H

#include "ra_sci.h"

/* ESP-12F 的 SCI2 和复位脚只交给 lwESP 用. */
ra_status_t board_wifi_init(void);
ra_sci_t *board_wifi_uart(void);
void board_wifi_set_reset(bool assert);

#endif
