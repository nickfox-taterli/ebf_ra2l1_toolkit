#ifndef APP_INSTRUMENTS_H
#define APP_INSTRUMENTS_H
#include <stdbool.h>
#include <stdint.h>

enum {
    LAB_IIC_TARGET = 0x67,
    LAB_SPI_TARGET,
    LAB_PATTERN,
    LAB_METER,
};

bool spi_target_active(void);
uint8_t target_command(unsigned cmd, const uint8_t *p, unsigned n, uint8_t *out, unsigned *size);
uint8_t pattern_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size);
uint8_t meter_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size);
#endif
