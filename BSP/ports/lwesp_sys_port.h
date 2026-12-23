/*
 * lwESP 系统层在 FreeRTOS 上的类型映射. lwESP 的 system/lwesp_sys.h 按文件名 include 这个头,
 * 所以名字不能改, 目录要在 include 路径里.
 *
 * 互斥锁, 信号量, 队列, 任务句柄全部直接用 FreeRTOS 的原生句柄.
 */
#ifndef LWESP_SYS_PORT_H
#define LWESP_SYS_PORT_H

#include "FreeRTOS.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"

typedef SemaphoreHandle_t lwesp_sys_mutex_t;
typedef SemaphoreHandle_t lwesp_sys_sem_t;
typedef QueueHandle_t     lwesp_sys_mbox_t;
typedef TaskHandle_t      lwesp_sys_thread_t;
typedef UBaseType_t       lwesp_sys_thread_prio_t;

#define LWESP_SYS_MUTEX_NULL ((SemaphoreHandle_t)0)
#define LWESP_SYS_SEM_NULL   ((SemaphoreHandle_t)0)
#define LWESP_SYS_MBOX_NULL  ((QueueHandle_t)0)
#define LWESP_SYS_TIMEOUT    ((uint32_t)0xFFFFFFFFu) /* 等待超时的返回值 */

/*
 * lwESP 自己的两个线程 (收数据分发, 解析) 用这两项.
 * 优先级要比调用它的应用任务高, 不然应用阻塞等结果的时候没人解析回应.
 * 栈是字节数, 解析线程会在这个栈上跑应用的回调, 别给太小.
 */
#define LWESP_SYS_THREAD_PRIO (tskIDLE_PRIORITY + 3)
#define LWESP_SYS_THREAD_SS   (1536u)

#endif /* LWESP_SYS_PORT_H */
