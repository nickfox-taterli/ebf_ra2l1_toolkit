#ifndef APP_LAB_H
#define APP_LAB_H
#include <stdbool.h>
#include <stdint.h>

enum {
    LAB_BOARD = 0x52,
    LAB_ADC,
    LAB_I2C,
    LAB_SPI,
    LAB_PWM,
    LAB_SCOPE,
    LAB_DAC,
    LAB_RULE,
    LAB_PROFILE,
    LAB_STORE,
    LAB_BUS_SCAN,
    LAB_PRESET,
    LAB_WAVE,
    LAB_THERMAL,
};

uint8_t lab_dac(unsigned code);
void lab_init(void);
void lab_tick(void);
void lab_poll(void);
uint8_t lab_command(unsigned cmd, const uint8_t *data, unsigned n, uint8_t *out, unsigned *size);
bool lab_adc_valid(uint8_t pin);
uint8_t lab_adc_select(uint8_t pin, unsigned *channel);
uint8_t lab_sample(uint8_t pin, uint16_t *result);
void lab_lights(unsigned mask, unsigned leds);
bool lab_board_valid(const uint8_t *p, unsigned n);
void lab_board_set(const uint8_t *p, unsigned n, bool from_rule);
void lab_rule_mute(void);
#endif
