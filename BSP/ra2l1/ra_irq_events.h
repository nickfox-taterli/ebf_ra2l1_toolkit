#ifndef RA_IRQ_EVENTS_H
#define RA_IRQ_EVENTS_H

#include <stdint.h>

typedef enum {
    RA_EVT_SCI0_RXI,
    RA_EVT_SCI0_TXI,
    RA_EVT_SCI0_TEI,
    RA_EVT_SCI0_ERI,
    RA_EVT_SCI1_RXI,
    RA_EVT_SCI1_ERI,
    RA_EVT_SCI9_RXI,
    RA_EVT_SCI9_TXI,
    RA_EVT_SCI9_TEI,
    RA_EVT_SCI9_ERI,
    RA_EVT_SCI2_RXI,
    RA_EVT_SCI2_ERI,
    RA_EVT_SCI3_RXI,
    RA_EVT_SCI3_TXI,
    RA_EVT_SCI3_TEI,
    RA_EVT_SCI3_ERI,
    RA_EVT_CAN0_RXM,
    RA_EVT_CAN0_RXF,
    RA_EVT_CAN0_TXM,
    RA_EVT_GPT0_OVF,
    RA_EVT_GPT6_OVF,
    RA_EVT_GPT9_OVF,
    RA_EVT_ADC120_ADI,
    RA_EVT_IIC1_RXI,
    RA_EVT_IIC1_TXI,
    RA_EVT_IIC1_EEI,
    RA_EVT_SPI0_SPTI,
    RA_EVT_SPI0_SPRI,
    RA_EVT_GPT3_OVF,
    RA_EVT_GPT1_CCMPA,
    RA_EVT_GPT2_CCMPA,
    RA_EVT_GPT4_CCMPA,
    RA_EVT_GPT5_CCMPA,
    RA_EVT_GPT7_CCMPA,
    RA_EVT_GPT8_CCMPA,
    RA_EVT_COUNT
} ra_event_t;

#define RA_EVT_F_NVIC 0x01
#define RA_EVT_F_DTC  0x02

typedef struct {
    uint8_t iels[8]; /* 用 IRQ 槽位号对 8 取余来查, 0 表示该组不能选这个事件. */
    uint8_t flags;
} ra_event_info_t;

extern const ra_event_info_t g_ra_event_tbl[RA_EVT_COUNT];
#endif
