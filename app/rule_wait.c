#include "rule_wait.h"
#include "lab.h"
#include "pins.h"
#include "protocol.h"
#include "ra_delay.h"
#include "ra_gpio.h"
#include "FreeRTOS.h"
#include "task.h"
#include <string.h>

bool rule_test_valid(const uint8_t *p)
{
    if (p[0] == KEY || p[0] == KEY_UP) {
        return p[1] == 1 || p[1] == 2;
    }
    if (p[0] == HIGH || p[0] == LOW) {
        return pins_index(p[1]) >= 0;
    }
    return (p[0] == ABOVE || p[0] == BELOW) && lab_adc_valid(p[1]) && rule_u16(p + 2) < 4096;
}

uint8_t rule_test(unsigned mode, uint8_t pin, unsigned threshold, bool *match)
{
    if (mode == ABOVE || mode == BELOW) {
        uint16_t value;
        uint8_t err = lab_sample(pin, &value);
        if (err) {
            return err;
        }
        *match = mode == ABOVE ? value >= threshold : value <= threshold;
    } else {
        *match = ra_pin_read(pin) == (mode == HIGH || mode == KEY_UP);
    }
    return OK;
}

/* 组头 5 字节: 数量(最高位表示任一), 超时 u16, 有效窗口 u16.
 * 状态条件沿用原来 4 字节. 收包条件为类型, 长度, 接线, 偏移,
 * 再跟 CAN ID(仅 CAN), 匹配字节和可选掩码. */
enum { HEADER = 5, MASKED = 128 };

static bool is_packet(unsigned kind)
{
    return kind >= CAN_RX && kind <= TTL_RX;
}

static unsigned width(const uint8_t *p)
{
    if (!is_packet(p[0])) {
        return 4;
    }
    unsigned size = p[1] & 127;
    return (p[0] == CAN_RX ? 8 : 4) + (p[1] & MASKED ? 2 * size : size);
}

static uint32_t can_key(const uint8_t *p)
{
    uint32_t key;
    memcpy(&key, p + 4, 4);
    return key;
}

bool rule_wait_valid(const uint8_t *p, unsigned n, bool *adc)
{
    if (n < HEADER) {
        return false;
    }
    unsigned count = p[0] & 127;
    if (!count || count > WAIT_MAX || ((p[0] & WAIT_ANY) && rule_u16(p + 3))) {
        return false;
    }
    p += HEADER;
    n -= HEADER;
    for (unsigned i = 0; i < count; i++) {
        if (n < 4 || width(p) > n) {
            return false;
        }
        unsigned size = width(p);
        if (is_packet(p[0])) {
            unsigned len = p[1] & 127;
            if ((p[0] == TTL_RX ? p[2] >= TTL_ROUTE_COUNT : p[2] != 0) ||
                (!len && (p[1] || p[3])) || len > 16 ||
                p[3] + len > (p[0] == CAN_RX ? 8u : 256u)) {
                return false;
            }
            if (p[0] == CAN_RX) {
                uint32_t id = can_key(p);
                if (id != UINT32_MAX && id > 0x7ff && (id >> 29) != 4) {
                    return false;
                }
            }
        } else if (!rule_test_valid(p)) {
            return false;
        } else if (p[0] == ABOVE || p[0] == BELOW) {
            *adc = true;
        }
        p += size;
        n -= size;
    }
    return n == 0;
}

void rule_wait_begin(rule_wait_t *w, const uint8_t *group, uint32_t now)
{
    /* 等到本步生效才接受报文. 循环回到同一个等待时也清掉上轮记录. */
    w->seen = 0;
    w->matches = 0;
    w->opened = now;
    __DMB();
    w->group = group;
}

static bool packet_matches(const uint8_t *p, unsigned route, uint32_t key,
                           const uint8_t *data, unsigned n)
{
    unsigned len = p[1] & 127;
    unsigned offset = p[3];
    bool mask = p[1] & MASKED;
    if (offset + len > n || (p[0] == TTL_RX && p[2] != route)) {
        return false;
    }
    if (p[0] == CAN_RX) {
        uint32_t id = can_key(p);
        if (id != UINT32_MAX && id != key) {
            return false;
        }
        p += 4;
    }
    p += 4;
    for (unsigned i = 0; i < len; i++) {
        unsigned diff = data[offset + i] ^ p[i];
        if (diff & (mask ? p[len + i] : 255)) {
            return false;
        }
    }
    return true;
}

/* CAN 在中断里到, 485 和 TTL 在主任务分包. 限制每帧至多检查 8 条,
 * 只在更新位图时短暂关中断, 防止两个来源互相盖掉. */
void rule_wait_receive(rule_wait_t *w, unsigned kind, unsigned route, uint32_t key,
                       const uint8_t *data, unsigned n)
{
    const uint8_t *g = w->group;
    if (!g) {
        return;
    }
    uint32_t now = xTaskGetTickCountFromISR();
    unsigned timeout = rule_u16(g + 1);
    if (timeout && now - w->opened >= timeout) {
        return;
    }
    const uint8_t *p = g + HEADER;
    for (unsigned i = 0; i < (g[0] & 127); i++, p += width(p)) {
        if (*p == kind && packet_matches(p, route, key, data, n)) {
            w->tick[i] = now;
            uint32_t mask = __get_PRIMASK();
            __disable_irq();
            w->seen |= 1u << i;
            __set_PRIMASK(mask);
        }
    }
}

uint8_t rule_wait_poll(rule_wait_t *w)
{
    const uint8_t *g = w->group;
    unsigned count = g[0] & 127;
    unsigned timeout = rule_u16(g + 1);
    unsigned window = rule_u16(g + 3);

    /* 电平和模拟量每轮都重新检查. 不能把先高后低的同一脚算成同时满足. */
    unsigned matches = 0;
    const uint8_t *p = g + HEADER;
    for (unsigned i = 0; i < count; i++, p += width(p)) {
        if (!is_packet(*p)) {
            bool match;
            uint8_t err = rule_test(*p, p[1], rule_u16(p + 2), &match);
            if (err) {
                return err;
            }
            if (match) {
                matches |= 1u << i;
            }
        }
    }
    taskENTER_CRITICAL();
    uint32_t now = xTaskGetTickCountFromISR();
    if (window) {
        for (unsigned i = 0; i < count; i++) {
            if ((w->seen & (1u << i)) && now - w->tick[i] > window) {
                w->seen &= ~(1u << i);
            }
        }
    }
    matches |= w->seen;
    taskEXIT_CRITICAL();

    w->matches = matches;
    if ((g[0] & WAIT_ANY) ? matches != 0 : matches == (1u << count) - 1u) {
        w->group = NULL;
        return OK;
    }
    return timeout && now - w->opened >= timeout ? WAIT_EXPIRED : OK;
}

/* 只在新等待动作执行中附加状态. 老程序仍然收到原来 28 字节. */
unsigned rule_wait_status(const rule_wait_t *w, uint8_t *out)
{
    const uint8_t *g = w->group;
    if (!g) {
        return 0;
    }
    unsigned timeout = rule_u16(g + 1);
    uint32_t elapsed = ra_millis() - w->opened;
    uint16_t left = elapsed < timeout ? timeout - elapsed : 0;
    memcpy(out, g, HEADER);
    out[5] = w->matches;
    memcpy(out + 6, &left, 2);
    return 8;
}
