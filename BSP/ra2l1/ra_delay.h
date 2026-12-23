/*
 * 时间基准: 微秒级忙等和毫秒计数.
 *
 * 芯片级的驱动不能依赖 FreeRTOS, 但收发超时又要有个时间参考, 所以自己维护一套:
 *   - 忙等: Cortex-M23 没有周期计数器, SysTick 跑起来之后借它的硬件计数器, 之前用粗略循环
 *   - 毫秒计数: 默认只累计在忙等里花掉的时间; 板级会覆盖 ra_time_ms(), 换成 FreeRTOS 的 tick
 *
 * 这里的函数在任何上下文都能用 (包括中断), 但忙等会占着 CPU, 别拿它当 vTaskDelay 的替代品.
 */
#ifndef RA_DELAY_H
#define RA_DELAY_H

#include <stdbool.h>
#include <stdint.h>

/* 开机以来在忙等里花掉的时间, 毫秒. 主要给 ra_time_ms() 的默认实现用. */
uint32_t ra_delay_elapsed_ms(void);

/* 忙等大约 us 微秒. */
void ra_delay_us(uint32_t us);

/* 毫秒计数. 默认等于 ra_delay_elapsed_ms(), 板级可以覆盖成真正的系统时间 (见下面). */
uint32_t ra_time_ms(void);

/* 当前毫秒数, 就是 ra_time_ms(). */
uint32_t ra_millis(void);

/*
 * 超时判断. 回绕是安全的.
 *   uint32_t t0 = ra_millis();
 *   while (没完成) { if (ra_timeout(t0, 100)) return RA_ERR_TIMEOUT; }
 */
bool ra_timeout(uint32_t start_ms, uint32_t duration_ms);

#endif
