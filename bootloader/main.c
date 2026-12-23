#include "image.h"
#include "protocol.h"
#include "board_config.h"
#include "ra_clock.h"
#include "ra_delay.h"

static void start_app(void)
{
    const uint32_t *vectors = (const uint32_t *)APP_BASE;
    __disable_irq();
    SysTick->CTRL = 0;
    NVIC->ICER[0] = UINT32_MAX;
    NVIC->ICPR[0] = UINT32_MAX;
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
    SCB->VTOR = APP_BASE;
    __DSB();
    __ISB();
    /* 换栈后不能再用当前函数的局部变量. */
    __asm volatile ("msr msp, %0\n cpsie i\n bx %1" :: "r"(vectors[0]), "r"(vectors[1]) : "memory");
    __builtin_unreachable();
}

static void rescue(void)
{
    if (!protocol_init()) firmware_reset(BOOT_RESCUE);
    for (;;) {
        protocol_poll();
        ra_delay_us(100);
    }
}

__attribute__((noinline, externally_visible)) int main(void)
{
    uint32_t request = firmware_take_request();
    if (ra_clock_init() != RA_OK) for (;;) __NOP();
    ra_module_clock('C', 28, false);
    if (request == BOOT_RESCUE || !ra_pin_read(BOARD_RESCUE_PIN)) rescue();

    bool valid = app_valid();
    if (request == BOOT_INSTALL || !valid) {
        uint32_t result = install_image();
        firmware_set_result(result);
        /* 认证失败时旧 APP 可能还在. 擦写异常也必须从头验一次. */
        valid = app_valid();
    }
    if (valid) start_app();
    rescue();
}
