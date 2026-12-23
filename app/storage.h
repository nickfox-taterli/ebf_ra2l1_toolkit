#ifndef APP_STORAGE_H
#define APP_STORAGE_H
#include <stdint.h>
void profile_boot(void);
uint32_t profile_boots(void);
uint32_t profile_minutes(void);
void history_poll(void);
void history_reschedule(void);
uint8_t history_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size);
uint8_t storage_command(unsigned cmd, const uint8_t *data, unsigned n, uint8_t *out, unsigned *size);
#endif
