#ifndef APP_WIFI_H
#define APP_WIFI_H
#include <stdbool.h>
#include <stdint.h>
#include "lwesp/lwesp.h"

#define ESP_PAGE 256u
#define ESP_SECTOR 4096u

/* 固定长度的二进制应答, SSID 不包含尾零. */
typedef struct {
    uint8_t state, ip[4], capacity[4], listening, ssid[32];
} wifi_info_t;

/* 0F 地址按网络顺序逐字节放, RSSI 是小端有符号数. */
typedef struct {
    uint8_t dhcp, listening, ip[4], gateway[4], mask[4], mac[6];
    uint8_t connected, channel, rssi[2], ssid[32];
} wifi_ipv4_t;

void wifi_init(void);
bool wifi_join(const uint8_t *params, size_t length);
bool wifi_listen(bool on);
void wifi_poll(void);
bool wifi_status(wifi_info_t *out);
bool wifi_ipv4(wifi_ipv4_t *out);
bool wifi_address(const uint8_t *params, unsigned n);
bool wifi_storage(lwesp_sysflash_op_t op, uint32_t offset, uint8_t *data, unsigned n);
#endif
