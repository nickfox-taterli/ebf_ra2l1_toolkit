#ifndef RA_CLOCK_H
#define RA_CLOCK_H

#include <stdbool.h>
#include <stdint.h>
#include "ra_status.h"

/* HOCO 48 MHz, SCI/SPI/CRC/AES 用二分频的 PCLKB. */
#define RA_CLK_ICLK_HZ  48000000UL
#define RA_CLK_PCLKD_HZ 48000000UL
#define RA_CLK_PCLKB_HZ 24000000UL

ra_status_t ra_clock_init(void);
void ra_module_clock(uint8_t reg, uint8_t bit, bool stop);

#endif
