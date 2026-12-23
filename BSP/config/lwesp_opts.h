#ifndef LWESP_OPTS_H
#define LWESP_OPTS_H

/* ESP-12F 只跑站点模式. 复位后沿用保存的 AP, 不恢复出厂设置. */
#define LWESP_CFG_ESP8266                   1
#define LWESP_CFG_MODE_STATION              1
#define LWESP_CFG_MODE_ACCESS_POINT         0
#define LWESP_CFG_RESTORE_ON_INIT           0
#define LWESP_CFG_RESET_DELAY_DEFAULT       100
#define LWESP_CFG_MAX_SSID_LENGTH           33
#define LWESP_CFG_KEEP_ALIVE                0

/* 大帧拆成几块 pbuf 交给回调, 给 32 KB RAM 留点余量. */
#define LWESP_CFG_MAX_CONNS                 2
#define LWESP_CFG_RCV_BUFF_SIZE             512
#define LWESP_CFG_CONN_MAX_RECV_BUFF_SIZE   512
#define LWESP_MEM_SIZE                      3072
#define LWESP_CFG_THREAD_PRODUCER_MBOX_SIZE 8
#define LWESP_CFG_THREAD_PROCESS_MBOX_SIZE  8
#endif
