#ifndef APP_RECORDER_H
#define APP_RECORDER_H

#include <stdbool.h>
#include <stdint.h>

enum {
    LOG_START = 0x60,
    LOG_STOP,
    LOG_STATUS,
    LOG_READ,
    LOG_CLEAR,
    LOG_ADC,
    LOG_HISTORY,
    LOG_LOGIC = 0x6e,
};

enum {
    SOURCE_CAN = 1,
    SOURCE_RS485,
    SOURCE_TTL,
    SOURCE_GPIO,
    SOURCE_ADC,
    SOURCE_LOGIC,
};

/* flags 位 0 为发送方向, TTL 还把接线编号放到高四位. */
void recorder_put(uint8_t source, uint8_t flags, const void *data, unsigned n);
void recorder_poll(void);
bool recorder_stop(void);
#define ADC_BLOCK_POINTS 236u
bool recorder_adc_write(const uint8_t *pins, unsigned lanes, unsigned reference, unsigned hz,
                        unsigned index, const uint16_t *values, unsigned stride, unsigned count);
/* 每块自带通道顺序和首样本序号, 从中间任意一块也能恢复时间和接线. */
typedef struct {
    uint8_t bank, lanes;
    uint16_t count;
    uint32_t hz, offset;
    uint8_t order[8];
    uint8_t bits[464];
} logic_block_t;

bool recorder_logic_write(const logic_block_t *data);
void recorder_sample_end(bool error);
unsigned recorder_bytes(void);
uint8_t recorder_command(unsigned cmd, const uint8_t *data, unsigned n, uint8_t *out, unsigned *size);
#endif
