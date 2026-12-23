/*
 * lwESP 低层移植: SCI2 串口, 复位脚, 内存池.
 *
 * 串口接收是中断环形缓冲 (ra_sci), 这里起一个线程从缓冲里搬数据喂给 lwesp_input().
 * 间接输入模式 (LWESP_CFG_INPUT_USE_PROCESS = 0) 下 lwESP 自己有接收缓冲,
 * 搬运线程 2 ms 轮询一次就够, 不需要 SCI 中断里再发信号量.
 *
 * 发送走轮询 (ra_sci_write), AT 命令都很短, 不值得开 DMA.
 */
#include "lwesp/lwesp.h"
#include "lwesp/lwesp_input.h"
#include "lwesp/lwesp_mem.h"
#include "system/lwesp_ll.h"

#include "FreeRTOS.h"
#include "task.h"

#include "board_wifi.h"
#include "board_config.h"

/* lwESP 内部分配器的内存池. 站点 + 2 连接的规模, 大小由 lwesp_opts.h 定 (3 KB). */

static uint8_t mem_region[LWESP_MEM_SIZE] __attribute__((aligned(4)));
static uint8_t     initialized;
static volatile uint8_t is_running;

/* 串口搬运线程 */
static void uart_ll_thread(void *arg)
{
    uint8_t  buf[64];
    (void)arg;

    while (is_running != 0u) {
        int n = ra_sci_read(board_wifi_uart(), buf, sizeof(buf));
        if (n > 0) {
            (void)lwesp_input(buf, (size_t)n);
        } else {
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
    vTaskDelete(NULL);
}

static size_t send_data(const void *data, size_t len)
{
    /* 大块波形在现有 115200 8N1 上发完要超过 100 ms.
     * 给整次写入留出线上时间, 保持原有引脚, 波特率和超时余量. */
    uint32_t timeout = 100u + (uint32_t)len * 10000u / BOARD_WIFI_BAUD;
    return len && ra_sci_write(board_wifi_uart(), data, len, timeout) == RA_OK ? len : 0;
}

static uint8_t reset_device(uint8_t state)
{
    board_wifi_set_reset(state != 0u);
    return 1u;
}

lwespr_t lwesp_ll_init(lwesp_ll_t *ll)
{
    if (!initialized) {
        lwesp_mem_region_t regions[] = { { mem_region, sizeof(mem_region) } };

        (void)lwesp_mem_assignmemory(regions, 1u);
        ll->send_fn  = send_data;
        ll->reset_fn = reset_device;
        if (board_wifi_init() != RA_OK) return lwespERR;
    } else {
        /* AT 口波特率可能被改过, ra_sci_set_baud 在这里生效 */
        (void)ra_sci_set_baud(board_wifi_uart(), ll->uart.baudrate);
    }

    if (!is_running) {
        is_running = 1u;
        if (xTaskCreate(uart_ll_thread, "lwesp_uart", 640u / sizeof(StackType_t), NULL,
                        LWESP_SYS_THREAD_PRIO, NULL) != pdPASS) {
            is_running = 0u;
            return lwespERR;
        }
    }
    initialized = 1u;
    return lwespOK;
}

lwespr_t lwesp_ll_deinit(lwesp_ll_t *ll)
{
    is_running = 0u; /* 线程自己退出 */
    initialized = 0u;
    LWESP_UNUSED(ll);
    return lwespOK;
}
