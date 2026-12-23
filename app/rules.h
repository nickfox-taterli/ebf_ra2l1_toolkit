#ifndef APP_RULES_H
#define APP_RULES_H
#include <stdint.h>
#include <stdbool.h>
enum { RULE_IIC = 6, RULE_SPI };
bool rule_uses_adc(void);
void rule_event(uint8_t source, uint8_t flags, const void *data, unsigned n);
void rule_poll(void);
uint8_t rule_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size);
uint8_t preset_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size);
#endif
