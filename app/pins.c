#include "recorder.h"
#include "pins.h"
#include "lab.h"
#include "board_config.h"
#include "protocol.h"
#include "FreeRTOS.h"
#include "task.h"

/* 顺序和原理图第 9 页一致. 电源和 MD 也传给上位机画接线图,
 * 这些编号没有对应的端口, 不能传给 GPIO 驱动. */
enum { GND = 0xf0, V33, V5, MD };
#define P(port, bit) RA_PIN(port, bit)
static const uint8_t pins[] = {
    /* J10, 每两个数是一列, 先下排奇数脚, 再上排偶数脚. */
    V5, V5, V5, V5, V33, V33, V33, V33, GND, P(2,0),
    GND, GND, P(4,7), P(4,2), P(0,3), P(0,8), P(4,15), P(7,14), P(4,14), P(7,8),
    GND, GND, GND, GND, P(2,8), MD, P(0,11), P(3,7), P(3,5), P(3,6),
    P(8,8), P(0,10), P(3,3), P(3,4), P(8,9), P(0,13), P(0,12), P(0,15), P(0,14), P(5,5),
    P(1,13), P(1,14), P(5,0), P(6,3), P(6,9), P(6,10), P(1,15), P(6,8), GND, GND,
    /* J9 和 J11, 先 1 到 6, 再 7 到 12. */
    P(2,6), P(2,3), P(2,2), P(2,4), GND, V33,
    P(0,4), P(0,5), P(0,6), P(0,7), GND, V33,
    P(1,3), BOARD_TTL_TX_PIN, BOARD_TTL_RX_PIN, P(1,2), GND, V33,
    P(1,4), P(1,5), P(1,6), P(1,7), GND, V33,
    /* U11 的 3, 4 脚板上已经有 2.2k 上拉. */
    V33, GND, P(4,8), P(4,9), P(5,3), P(5,4),
};
_Static_assert(sizeof(pins) == 80, "connector layout");

enum { INPUT, PULLUP, LOW, HIGH, UART_TX, UART_RX, FIXED };
static volatile uint8_t modes[sizeof(pins)];

/* 只允许一个定时脉冲, 其它脚仍可以读写. 不靠主机 sleep 或网络往返收尾. */
static volatile uint16_t remaining;
static uint8_t pulse_index;
static uint8_t restore;

/* R52 是 ESP 预留的零欧位. 原理图标 NC, MCU 侧焊盘接 P205, 不占普通排针编号. */
#define R52 0xffu

static void configure_pin(unsigned index, uint8_t mode, uint8_t psel)
{
    const ra_pin_cfg_t cfg = {
        .pin = index == R52 ? P(2,5) : pins[index],
        .psel = psel,
        .dir_out = mode == LOW || mode == HIGH || mode == UART_TX ||
                   mode == PIN_OD_LOW || mode == PIN_OD_RELEASE,
        .open_drain = mode == PIN_OD_LOW || mode == PIN_OD_RELEASE,
        .level = mode == HIGH || mode == UART_TX || mode == PIN_OD_RELEASE,
        .pull_up = mode == PULLUP || mode == UART_RX,
    };
    ra_pin_cfg(&cfg);
    if (index != R52) {
        modes[index] = mode;
    }
}

void vApplicationTickHook(void)
{
    lab_tick();
    if (remaining && !--remaining) {
        configure_pin(pulse_index, restore, RA_PSEL_GPIO);
    }
}

int pins_index(uint8_t pin)
{
    if (pin < GND && pin != P(2,0)) {
        for (unsigned i = 0; i < sizeof(pins); i++) {
            if (pins[i] == pin) {
                return i;
            }
        }
    }
    return -1;
}

bool pins_take(uint8_t pin, uint8_t owner)
{
    int i = pins_index(pin);
    if (i < 0 || modes[i] != INPUT) {
        return false;
    }
    modes[i] = owner;
    return true;
}

void pins_give(uint8_t pin, uint8_t owner)
{
    int i = pins_index(pin);
    if (i >= 0 && modes[i] == owner) {
        configure_pin(i, INPUT, RA_PSEL_GPIO);
    }
}

/* 表 17.6 到 17.9. 表中是排针总表的下标, TX 在前.
 * 同一个 SCI 只选一个 RX, 其余复用位置继续给 GPIO 用. */
typedef struct {
    uint8_t channel;
    uint8_t tx;
    uint8_t rx;
    uint8_t psel;
} route_t;

static const route_t routes[] = {
    {BOARD_TTL_SCI_CH, 63, 64, RA_PSEL_SCI_A}, /* J11-2, J11-3 */
    {9, 51, 52, RA_PSEL_SCI_C},               /* J9-2, J9-3 */
    {3, 77, 76, RA_PSEL_SCI_C},               /* U11-4, U11-3 */
    {0, 63, 68, RA_PSEL_SCI_A},               /* J11-2, J11-7 */
    {0, 63, 50, RA_PSEL_SCI_A},               /* J11-2, J9-1 */
    {0, R52, 64, RA_PSEL_SCI_A},              /* P205, J11-3 */
    {0, R52, 68, RA_PSEL_SCI_A},              /* P205, J11-7 */
    {0, R52, 50, RA_PSEL_SCI_A},              /* P205, J9-1 */
};
_Static_assert(sizeof(routes) / sizeof(routes[0]) == TTL_ROUTE_COUNT, "TTL routes");

/* 查通道不会碰引脚, 可以先判断和正在收发的串口是否冲突. */
int pins_ttl_channel(unsigned route)
{
    return route < TTL_ROUTE_COUNT ? routes[route].channel : -1;
}

int pins_ttl(unsigned route, bool enable, bool tx, bool rx)
{
    if (route >= TTL_ROUTE_COUNT) {
        return -1;
    }
    const route_t *r = &routes[route];
    bool tx_taken = tx && r->tx != R52 && modes[r->tx] != INPUT;
    if (enable && (tx_taken || (rx && modes[r->rx] != INPUT))) {
        return -1;
    }
    uint8_t psel = enable ? r->psel : RA_PSEL_GPIO;
    if (tx) {
        configure_pin(r->tx, enable ? UART_TX : INPUT, psel);
    }
    if (rx) {
        configure_pin(r->rx, enable ? UART_RX : INPUT, psel);
    }
    return r->channel;
}

/* 只有输出模式能设置脉冲, 到期按原来的驱动方式恢复. */
bool pins_gpio_mode(unsigned mode, unsigned ms)
{
    if (mode == LOW || mode == HIGH || mode == PIN_OD_LOW || mode == PIN_OD_RELEASE) {
        return true;
    }
    return !ms && (mode == INPUT || mode == PULLUP);
}

static uint8_t change(const uint8_t *data)
{
    unsigned i = data[0];
    unsigned mode = data[1];
    uint16_t ms = data[2] | (data[3] << 8);
    if (i >= sizeof(pins) || pins[i] >= GND || pins[i] == P(2,0) || !pins_gpio_mode(mode, ms)) {
        return INVALID;
    }

    taskENTER_CRITICAL();
    if (!pins_gpio_mode(modes[i], 0) || (remaining && (ms || i == pulse_index))) {
        taskEXIT_CRITICAL();
        return BUSY;
    }
    if (ms) {
        pulse_index = i;
        restore = modes[i];
        remaining = ms;
    }
    configure_pin(i, mode, RA_PSEL_GPIO);
    taskEXIT_CRITICAL();
    return OK;
}

uint8_t pins_command(unsigned cmd, const uint8_t *data, unsigned n, uint8_t *out, unsigned *size)
{
    if (cmd == PINS_SET && n == 4) {
        uint8_t status = change(data);
        if (status != OK) {
            return status;
        }
        recorder_put(SOURCE_GPIO, true, data, n);
    } else if (cmd != PINS_LIST || n) {
        return INVALID;
    }

    for (unsigned i = 0; i < sizeof(pins); i++) {
        uint8_t pin = pins[i];
        *out++ = pin;
        *out++ = pin >= GND ? FIXED : modes[i];
        *out++ = pin < GND && ra_pin_read(pin);
    }
    *out++ = remaining ? pulse_index : 0xff;
    *size += 3 * sizeof(pins) + 1;
    return OK;
}
