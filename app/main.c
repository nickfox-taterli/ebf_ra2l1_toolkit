#include "recorder.h"
#include "FreeRTOS.h"
#include "task.h"
#include "ra_clock.h"
#include "ra_delay.h"
#include "protocol.h"
#include "wifi.h"
#include "rs485.h"
#include "lab.h"
#include "storage.h"

/* 打包时用 objcopy 填入, 保证调试器和升级工具看到同一份镜像. */
const image_header_t image_header __attribute__((section(".manifest"), used)) = {0};

uint32_t ra_time_ms(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) {
        return ra_delay_elapsed_ms();
    }

    return (uint32_t)xTaskGetTickCount();
}

static void app_task(void *arg)
{
    (void)arg;
    if (!protocol_init()) {
        firmware_reset(BOOT_RESCUE);
    }
    /* 上电先让 485 释放总线. 收发参数等上位机下发, CAN 也按命令启动. */
    rs485_init();
    lab_init();
    wifi_init();
    profile_boot();

    /* 串口和 WiFi 在同一任务里处理, 共用外设的收发队列. */
    for (;;) {
        rs485_poll();
        lab_poll();
        recorder_poll();
        history_poll();
        protocol_poll();
        wifi_poll();
        vTaskDelay(1);
    }
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    (void)task;
    (void)name;
    firmware_reset(BOOT_RESCUE);
}

void vApplicationMallocFailedHook(void)
{
    firmware_reset(BOOT_RESCUE);
}

int main(void)
{
    if (ra_clock_init() != RA_OK ||
        xTaskCreate(app_task, "app", 768, NULL, tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
        firmware_reset(BOOT_RESCUE);
    }
    vTaskStartScheduler();
    firmware_reset(BOOT_RESCUE);
}
