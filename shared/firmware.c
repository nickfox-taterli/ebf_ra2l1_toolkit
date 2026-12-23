#include "firmware.h"
#include "R7FA2L1AB.h"

#define MAIL_MAGIC 0x31514552u
static volatile struct {
    uint32_t magic, request, inverse, result;
} mail __attribute__((section(".mailbox")));

void firmware_reset(uint32_t request)
{
    __disable_irq();
    mail.inverse = ~request;
    mail.request = request;
    mail.magic = MAIL_MAGIC;
    __DSB();
    NVIC_SystemReset();
}

uint32_t firmware_take_request(void)
{
    /* 冷启动时不要读没初始化过的 SRAM. SWRF 读到 1 再写 0 清掉. */
    uint32_t request = BOOT_NORMAL;
    if (R_SYSTEM->RSTSR1_b.SWRF) {
        R_SYSTEM->RSTSR1_b.SWRF = 0;
        if (mail.magic == MAIL_MAGIC && mail.inverse == ~mail.request) {
            request = mail.request;
        }
    }
    mail.magic = 0;
    mail.result = RESULT_NONE;
    return request;
}

void firmware_set_result(uint32_t result) { mail.result = result; }
uint32_t firmware_result(void) { return mail.result; }
