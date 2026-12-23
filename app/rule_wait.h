#ifndef APP_RULE_WAIT_H
#define APP_RULE_WAIT_H
#include <stdbool.h>
#include <stdint.h>

enum { PERIOD = 1, HIGH, LOW, ABOVE, BELOW, KEY, CAN_RX, RS_RX, TTL_RX, IIC_RX, SPI_RX, START, KEY_UP };
enum { WAIT_EXPIRED = 6, WAIT_MAX = 8, WAIT_ANY = 128 };

/* 只给含组合等待的规则分配一份. 记命中时间, 不拷贝接收队列. */
typedef struct {
    const uint8_t *volatile group;
    uint32_t opened;
    volatile uint32_t tick[WAIT_MAX];
    volatile uint8_t seen;
    uint8_t matches;
} rule_wait_t;

static inline unsigned rule_u16(const uint8_t *p)
{
    return p[0] | (p[1] << 8);
}

bool rule_test_valid(const uint8_t *p);
uint8_t rule_test(unsigned mode, uint8_t pin, unsigned threshold, bool *match);
bool rule_wait_valid(const uint8_t *p, unsigned n, bool *adc);
void rule_wait_begin(rule_wait_t *w, const uint8_t *group, uint32_t now);
void rule_wait_receive(rule_wait_t *w, unsigned kind, unsigned route, uint32_t key,
                       const uint8_t *data, unsigned n);
uint8_t rule_wait_poll(rule_wait_t *w);
unsigned rule_wait_status(const rule_wait_t *w, uint8_t *out);

#endif
