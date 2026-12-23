#ifndef APP_TIMING_H
#define APP_TIMING_H
#include <stdint.h>
#include <stdbool.h>
unsigned timer_divider(unsigned hz, bool narrow, uint32_t *ticks);
bool timing_adc_busy(void);
bool wave_running(void);
uint8_t wave_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size);

uint8_t trace_page(const uint8_t *p, unsigned n, uint8_t **frame, unsigned *size);
uint8_t timing_command(unsigned cmd, const uint8_t *p, unsigned n, uint8_t *out, unsigned *size);
uint8_t adc_log_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size, unsigned available);
uint8_t logic_log_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size, unsigned blocks);
bool sample_log_stop(void);
unsigned sample_log_bytes(void);
void timing_poll(void);
void timing_resources(uint8_t *out);
#endif
