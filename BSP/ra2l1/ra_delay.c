#include "ra_delay.h"

#include "R7FA2L1AB.h"

#include "ra_clock.h"

#define CYCLES_PER_US (RA_CLK_ICLK_HZ / 1000000UL)

static uint32_t s_elapsed_ms;
static uint32_t s_elapsed_us_remainder;

/* SysTick 在跑的话 (FreeRTOS 配好了 1 ms 重装), 就能拿它的计数器量很短的时间 */
static bool systick_running(void)
{
    return (SysTick->CTRL & SysTick_CTRL_ENABLE_Msk) != 0UL;
}

/* 最多等 400 us, 保证中间不会跨过一次重装 */
static void delay_us_systick(uint32_t us)
{
    uint32_t start = SysTick->VAL;
    uint32_t ticks = us * CYCLES_PER_US;

    for (;;) {
        uint32_t now     = SysTick->VAL;
        uint32_t elapsed = (now <= start) ? (start - now) : (start + (SysTick->LOAD + 1UL) - now);

        if (elapsed >= ticks) {
            return;
        }
    }
}

/* SysTick 还没跑的时候用循环凑合, 按每次循环大约 6 个周期估 */
static void delay_us_loop(uint32_t us)
{
    uint32_t loops = us * (CYCLES_PER_US / 6UL);

    while (loops-- > 0UL) {
        __NOP();
    }
}

uint32_t ra_delay_elapsed_ms(void)
{
    return s_elapsed_ms;
}

void ra_delay_us(uint32_t us)
{
    s_elapsed_ms += (us + s_elapsed_us_remainder) / 1000UL;
    s_elapsed_us_remainder = (us + s_elapsed_us_remainder) % 1000UL;

    if (systick_running()) {
        while (us > 400UL) {
            delay_us_systick(400);
            us -= 400UL;
        }
        delay_us_systick(us);
    } else {
        delay_us_loop(us);
    }
}

/* 默认实现: 只有忙等花掉的时间. 板级会覆盖它. */
__attribute__((weak)) uint32_t ra_time_ms(void)
{
    return s_elapsed_ms;
}

uint32_t ra_millis(void)
{
    return ra_time_ms();
}

/*
 * 微秒时间戳: 毫秒计数 + SysTick 计数器在当前这一毫秒里的位置.
 * SysTick 往下数, 数到 0 重新装成 LOAD, 所以 LOAD+1 就是一毫秒的周期.
 *
 * 读的时候要注意: 计数器回绕和毫秒计数加 1 不是同时发生的 (计数先回绕, 中断后加),
 * 所以读三次, 中间要是回绕了就重来, 保证拿到的是同一毫秒里的数据.
 */
bool ra_timeout(uint32_t start_ms, uint32_t duration_ms)
{
    return (uint32_t)(ra_time_ms() - start_ms) >= duration_ms;
}
