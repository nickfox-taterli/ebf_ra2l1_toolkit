#ifndef APP_BUSES_H
#define APP_BUSES_H
#include <stdint.h>
#include <stdbool.h>
bool eeprom_half(uint8_t slot, uint8_t *data, bool write);

uint8_t bus_command(unsigned cmd, const uint8_t *data, unsigned n, uint8_t *out, unsigned *size);
#endif
