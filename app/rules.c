#include "rules.h"
#include "rule_wait.h"
#include "instruments.h"
#include "timing.h"
#include "app_memory.h"
#include "can.h"
#include "lab.h"
#include "pins.h"
#include "protocol.h"
#include "ra_delay.h"
#include "ra_gpio.h"
#include "recorder.h"
#include "rs485.h"
#include "FreeRTOS.h"
#include "task.h"
#include <string.h>

/* 主机把积木或 JSON 编成变长指令. 每轮最多走一步, 等条件时总线照常工作.
 * 不支持跳到任意字节, 只允许四层结构化分支和循环. */
enum { OP_IF = 0x70, OP_ELSE, OP_END, OP_REPEAT, OP_WAIT, OP_UNTIL, OP_WHILE, OP_BREAK, OP_GROUP };
enum { DEPTH = 4 };

typedef struct {
    uint16_t body, after, left;
} loop_t;

typedef struct {
    loop_t loops[DEPTH];
    uint32_t deadline;
    uint8_t depth;
    bool waiting, adc, grouped;
} execution_t;

typedef struct {
    uint8_t kind, pin, once, prefix;
    uint32_t interval, value;
    uint8_t bytes[];
} program_t;

typedef struct {
    uint32_t kind, fires, completed, missed, error, bytes, step;
} stats_t;

static stats_t stats;
static program_t *volatile program;
static volatile bool pending;
static bool previous;
static uint32_t due;
static unsigned at;

/* 运行状态紧跟在字节码后面, 不用规则时整块归还. */
static execution_t *execution(program_t *r, unsigned n)
{
    return (execution_t *)((uint8_t *)r + ((n + 3u) & ~3u));
}

bool rule_uses_adc(void)
{
    return program && execution(program, stats.bytes)->adc;
}

/* 等待组的接收状态按需跟在执行栈后, 一条规则只会停在一个等待点. */
static rule_wait_t *group_state(execution_t *x)
{
    return (rule_wait_t *)(x + 1);
}

/* 入口触发和动作里的等待独立匹配, 都不取走实时队列中的记录. */
void rule_event(uint8_t source, uint8_t flags, const void *data, unsigned n)
{
    program_t *r = program;
    if (!r || (flags & 1)) {
        return;
    }
    unsigned kind;
    if (source >= SOURCE_CAN && source <= SOURCE_TTL) {
        kind = CAN_RX + source - SOURCE_CAN;
    } else if (source == RULE_IIC || source == RULE_SPI) {
        kind = IIC_RX + source - RULE_IIC;
    } else {
        return;
    }
    uint32_t key = 0;
    if (kind == CAN_RX) {
        if (n != sizeof(can_record_t)) {
            return;
        }
        const can_record_t *frame = data;
        key = frame->key;
        n = (key & (1u << 30)) ? 0 : frame->dlc;
        data = frame->data;
    }
    unsigned route = flags >> 4;
    execution_t *x = execution(r, stats.bytes);
    if (x->grouped && kind <= TTL_RX) {
        rule_wait_receive(group_state(x), kind, route, key, data, n);
    }
    if (r->kind == kind && (kind != CAN_RX || key == r->value) &&
        (kind != TTL_RX || route == r->pin) && n >= r->prefix &&
        !memcmp(data, r->bytes, r->prefix)) {
        if (pending) {
            stats.missed++;
        }
        pending = true;
    }
}

static void stop(uint8_t error)
{
    program_t *old = program;
    program = NULL;
    if (old) {
        lab_rule_mute();
        app_buffer_free(old);
    }
    at = 0;
    stats.kind = 0;
    stats.bytes = 0;
    stats.error = error;
}

static bool opens_block(unsigned op)
{
    return op == OP_IF || op == OP_REPEAT || op == OP_WHILE;
}

static bool has_condition(unsigned op)
{
    return op == OP_IF || op == OP_WAIT || op == OP_UNTIL || op == OP_WHILE;
}

static bool valid_step(unsigned cmd, const uint8_t *p, unsigned n)
{
    switch (cmd) {
    case OP_IF:
    case OP_WHILE:
    case OP_UNTIL:
    case OP_WAIT:
        if (n != (cmd == OP_WAIT ? 6u : 4u) || (cmd == OP_WAIT && !rule_u16(p + 4))) {
            return false;
        }
        return rule_test_valid(p);
    case OP_REPEAT:
        return n == 2 && rule_u16(p) && rule_u16(p) <= 1000;
    case OP_BREAK:
    case OP_ELSE:
    case OP_END:
        return !n;
    case LAB_IIC_TARGET:
        return n >= 3 && p[0] == 2 && p[1] + n - 2 <= 256;
    case LAB_BOARD:
        return lab_board_valid(p, n);
    case LAB_DAC:
        return n == 2 && (rule_u16(p) < 4096 || rule_u16(p) == UINT16_MAX);
    case PINS_SET:
        return n == 4 && pins_index(p[0]) >= 0 && pins_gpio_mode(p[1], rule_u16(p + 2));
    case CAN_SEND:
        return n == sizeof(can_frame_t) && p[4] <= 8;
    case RS_SEND:
        return n > 0;
    case TTL_SELECT:
        return n > 2 && p[0] < TTL_ROUTE_COUNT && p[1] == TTL_OPEN + (RS_SEND - RS_OPEN);
    default:
        return false;
    }
}

static uint8_t arm(const uint8_t *p, unsigned n)
{
    if (n < 12 || n > 1024 || !p[0] || p[0] > START || p[2] > 1 ||
        p[3] > 16 || ((p[0] < CAN_RX || p[0] == START) && p[3]) || (p[0] == CAN_RX && p[3] > 8) ||
        (p[0] == IIC_RX && p[3] > 2) || (p[0] == SPI_RX && p[3] > 1)) {
        return INVALID;
    }
    bool adc = p[0] == ABOVE || p[0] == BELOW;
    if (adc && !lab_adc_valid(p[1])) {
        return INVALID;
    }
    bool grouped = false;
    uint8_t stack[DEPTH];
    unsigned depth = 0;
    if (program) {
        return BUSY;
    }
    unsigned pos = 12 + p[3];
    if (pos >= n) {
        return INVALID;
    }
    while (pos < n) {
        if (pos + 4 > n || pos + 4 + p[pos + 1] > n) {
            return INVALID;
        }
        unsigned op = p[pos];
        if (op == OP_GROUP) {
            if (!rule_wait_valid(p + pos + 4, p[pos + 1], &adc)) {
                return INVALID;
            }
            grouped = true;
        } else if (!valid_step(op, p + pos + 4, p[pos + 1])) {
            return INVALID;
        }
        if (opens_block(op)) {
            if (depth == DEPTH) {
                return INVALID;
            }
            stack[depth++] = op;
        } else if (op == OP_BREAK) {
            /* 允许在 if/else 里跳出最近的一层循环. */
            unsigned i = depth;
            while (i && stack[i - 1] != OP_REPEAT && stack[i - 1] != OP_WHILE) {
                --i;
            }
            if (!i) {
                return INVALID;
            }
        } else if (op == OP_ELSE) {
            if (!depth || stack[depth - 1] != OP_IF) {
                return INVALID;
            }
            stack[depth - 1] = OP_ELSE;
        } else if (op == OP_END) {
            if (!depth) {
                return INVALID;
            }
            depth--;
        }
        if (has_condition(op) && (p[pos + 4] == ABOVE || p[pos + 4] == BELOW)) {
            adc = true;
        }
        pos += 4 + p[pos + 1];
    }
    if (depth) {
        return INVALID;
    }
    if (adc && timing_adc_busy()) {
        return BUSY;
    }
    unsigned bytes = ((n + 3u) & ~3u) + sizeof(execution_t);
    program_t *r = app_buffer_alloc(bytes + (grouped ? sizeof(rule_wait_t) : 0));
    if (!r) {
        return BUSY;
    }
    memcpy(r, p, n);
    if (!r->interval || r->interval > 86400000 ||
        ((r->kind == HIGH || r->kind == LOW) && pins_index(r->pin) < 0) ||
        (r->kind == KEY && r->pin != 1 && r->pin != 2) ||
        (r->kind == TTL_RX && r->pin >= TTL_ROUTE_COUNT) ||
        ((r->kind == ABOVE || r->kind == BELOW) && r->value > 4095)) {
        app_buffer_free(r);
        return INVALID;
    }
    execution_t *x = execution(r, n);
    *x = (execution_t){.adc = adc, .grouped = grouped};
    if (grouped) {
        rule_wait_t *w = group_state(x);
        *w = (rule_wait_t){0};
        /* 立即执行且第一步无延时, 从部署成功起就接收, 不留下首轮空隙. */
        if (r->kind == START && p[12] == OP_GROUP && !rule_u16(p + 14)) {
            rule_wait_begin(w, (uint8_t *)r + 16, ra_millis());
        }
    }
    stats = (stats_t){.kind = r->kind, .bytes = n};
    previous = false;
    pending = false;
    due = ra_millis() + (r->kind == PERIOD ? r->interval : 0);
    __DMB();
    program = r;
    return OK;
}

static uint8_t action(unsigned cmd, const uint8_t *p, unsigned len)
{
    unsigned n = 0;
    uint8_t scratch[241];
    if (cmd == LAB_BOARD) {
        lab_board_set(p, len, true);
        return OK;
    }
    if (cmd == PINS_SET) {
        uint8_t gpio[] = {pins_index(p[0]), p[1], p[2], p[3]};
        return pins_command(cmd, gpio, 4, scratch, &n);
    }
    if (cmd == LAB_IIC_TARGET) {
        return target_command(cmd, p, len, scratch, &n);
    }
    if (cmd == CAN_SEND) {
        return can_command(cmd, p, len, scratch, &n);
    }
    if (cmd == RS_SEND || cmd == TTL_SELECT) {
        return rs485_command(cmd, p, len, scratch, &n);
    }
    return lab_command(cmd, p, len, scratch, &n);
}

/* 装载时已校验长度和配对. 跳过整个嵌套块, 防止误进内层的 else. */
static unsigned skip(const uint8_t *buf, unsigned pos, bool allow_else)
{
    unsigned depth = 0;
    while (pos < stats.bytes) {
        unsigned op = buf[pos];
        pos += 4 + buf[pos + 1];
        if (opens_block(op)) {
            depth++;
        } else if (op == OP_END) {
            if (!depth) {
                break;
            }
            depth--;
        } else if (allow_else && !depth && op == OP_ELSE) {
            break;
        }
    }
    return pos;
}

void rule_poll(void)
{
    program_t *r = program;
    uint32_t now = ra_millis();
    if (!r || (int32_t)(now - due) < 0) {
        return;
    }
    const uint8_t *buf = (const uint8_t *)r;
    if (!at) {
        bool match;
        if (r->kind >= CAN_RX && r->kind <= SPI_RX) {
            if (!pending) {
                return;
            }
            taskENTER_CRITICAL();
            pending = false;
            taskEXIT_CRITICAL();
        } else if (r->kind != PERIOD && r->kind != START) {
            uint8_t err = rule_test(r->kind, r->pin, r->value, &match);
            if (err) {
                stop(err);
                return;
            }
            bool edge = match && !previous;
            previous = match;
            if (!edge) {
                return;
            }
        }
        stats.fires++;
        stats.step = 0;
        at = 12 + r->prefix;
        due = now + rule_u16(buf + at + 2);
    }
    if ((int32_t)(now - due) < 0) {
        return;
    }
    execution_t *x = execution(r, stats.bytes);
    unsigned op = buf[at];
    unsigned len = buf[at + 1];
    const uint8_t *args = buf + at + 4;
    unsigned next = at + 4 + len;
    if (op == OP_GROUP) {
        rule_wait_t *w = group_state(x);
        if (!w->group) {
            rule_wait_begin(w, args, now);
        }
        uint8_t err = rule_wait_poll(w);
        if (err) {
            stop(err);
            return;
        }
        if (w->group) {
            return;
        }
    } else if (has_condition(op)) {
        bool match;
        uint8_t err = rule_test(args[0], args[1], rule_u16(args + 2), &match);
        if (err) {
            stop(err);
            return;
        }
        /* 不在这里自旋. 即使无限等, 每次也只读一次输入, 主机随时能停. */
        if (!match && op == OP_UNTIL) {
            return;
        }
        if (!match && op == OP_WAIT) {
            if (!x->waiting) {
                x->waiting = true;
                x->deadline = now + rule_u16(args + 4);
            } else if ((int32_t)(now - x->deadline) >= 0) {
                stop(WAIT_EXPIRED);
            }
            return;
        }
        x->waiting = false;
        if (!match) {
            next = skip(buf, next, op == OP_IF);
        } else if (op == OP_WHILE) {
            /* left 为 0 表示条件循环. end 先弹栈再回到条件, 每轮重新判断. */
            x->loops[x->depth++] = (loop_t){at, skip(buf, next, false), 0};
        }
    } else if (op == OP_ELSE) {
        next = skip(buf, next, false);
    } else if (op == OP_REPEAT) {
        x->loops[x->depth++] = (loop_t){next, skip(buf, next, false), rule_u16(args)};
    } else if (op == OP_BREAK) {
        next = x->loops[--x->depth].after;
    } else if (op == OP_END) {
        if (x->depth && x->loops[x->depth - 1].after == next) {
            loop_t *loop = &x->loops[x->depth - 1];
            if (!loop->left) {
                next = loop->body;
                x->depth--;
            } else if (--loop->left) {
                next = loop->body;
            } else {
                x->depth--;
            }
        }
    } else {
        uint8_t err = action(op, args, len);
        if (err) {
            stop(err);
            return;
        }
    }
    stats.step++;
    at = next;
    if (at == stats.bytes) {
        stats.completed++;
        at = 0;
        due = now + r->interval;
        if (r->once || r->kind == START) {
            stop(OK);
        }
    } else {
        due = now + rule_u16(buf + at + 2);
        /* 前一步发送之后, 立即接住本轮接下来的快速应答. 显式延时则等到期. */
        if (buf[at] == OP_GROUP && due == now) {
            rule_wait_begin(group_state(x), buf + at + 4, ra_millis());
        }
    }
}

uint8_t rule_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    if (n == 1 && p[0] == 0) {
        stop(OK);
    } else if (n) {
        uint8_t err = arm(p, n);
        if (err) {
            return err;
        }
    }
    memcpy(out, &stats, sizeof(stats));
    *size += sizeof(stats);
    if (program) {
        execution_t *x = execution(program, stats.bytes);
        if (x->grouped) {
            *size += rule_wait_status(group_state(x), out + sizeof(stats));
        }
    }
    return OK;
}
