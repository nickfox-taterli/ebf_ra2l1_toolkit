/* lwESP 会在持锁时调用回调, 同一个任务可能再进来拿锁. */
#include "system/lwesp_sys.h"

#include "FreeRTOS.h"
#include "task.h"

#if LWESP_CFG_OS && !__DOXYGEN__

#include "lwesp_sys_port.h"

static SemaphoreHandle_t sys_mutex;

uint8_t
lwesp_sys_init(void) {
    sys_mutex = xSemaphoreCreateRecursiveMutex();
    return (sys_mutex != NULL) ? 1u : 0u;
}

uint32_t
lwesp_sys_now(void) {
    return (uint32_t)xTaskGetTickCount(); /* tick 配的 1 ms */
}

uint8_t
lwesp_sys_protect(void) {
    return lwesp_sys_mutex_lock(&sys_mutex);
}

uint8_t
lwesp_sys_unprotect(void) {
    return lwesp_sys_mutex_unlock(&sys_mutex);
}

uint8_t
lwesp_sys_mutex_create(lwesp_sys_mutex_t* p) {
    *p = xSemaphoreCreateRecursiveMutex();
    return (*p != NULL) ? 1u : 0u;
}

uint8_t
lwesp_sys_mutex_delete(lwesp_sys_mutex_t* p) {
    vSemaphoreDelete(*p);
    return 1u;
}

uint8_t
lwesp_sys_mutex_lock(lwesp_sys_mutex_t* p) {
    return (xSemaphoreTakeRecursive(*p, portMAX_DELAY) == pdPASS) ? 1u : 0u;
}

uint8_t
lwesp_sys_mutex_unlock(lwesp_sys_mutex_t* p) {
    return (xSemaphoreGiveRecursive(*p) == pdPASS) ? 1u : 0u;
}

uint8_t
lwesp_sys_mutex_isvalid(lwesp_sys_mutex_t* p) {
    return (p != NULL && *p != NULL) ? 1u : 0u;
}

uint8_t
lwesp_sys_mutex_invalid(lwesp_sys_mutex_t* p) {
    *p = LWESP_SYS_MUTEX_NULL;
    return 1u;
}

uint8_t
lwesp_sys_sem_create(lwesp_sys_sem_t* p, uint8_t cnt) {
    *p = xSemaphoreCreateBinary();
    if ((*p != NULL) && (cnt != 0u)) {
        (void)xSemaphoreGive(*p);
    }
    return (*p != NULL) ? 1u : 0u;
}

uint8_t
lwesp_sys_sem_delete(lwesp_sys_sem_t* p) {
    vSemaphoreDelete(*p);
    return 1u;
}

uint32_t
lwesp_sys_sem_wait(lwesp_sys_sem_t* p, uint32_t timeout) {
    uint32_t t;
    TickType_t ticks = (timeout != 0u) ? pdMS_TO_TICKS(timeout) : portMAX_DELAY;

    t = (uint32_t)xTaskGetTickCount();
    if (xSemaphoreTake(*p, ticks) == pdPASS) {
        return (uint32_t)(((uint32_t)xTaskGetTickCount() - t) * portTICK_PERIOD_MS);
    }
    return LWESP_SYS_TIMEOUT;
}

uint8_t
lwesp_sys_sem_release(lwesp_sys_sem_t* p) {
    return (xSemaphoreGive(*p) == pdPASS) ? 1u : 0u;
}

uint8_t
lwesp_sys_sem_isvalid(lwesp_sys_sem_t* p) {
    return (p != NULL && *p != NULL) ? 1u : 0u;
}

uint8_t
lwesp_sys_sem_invalid(lwesp_sys_sem_t* p) {
    *p = LWESP_SYS_SEM_NULL;
    return 1u;
}

uint8_t
lwesp_sys_mbox_create(lwesp_sys_mbox_t* b, size_t size) {
    *b = xQueueCreate((UBaseType_t)size, sizeof(void*));
    return (*b != NULL) ? 1u : 0u;
}

uint8_t
lwesp_sys_mbox_delete(lwesp_sys_mbox_t* b) {
    if (uxQueueMessagesWaiting(*b) != 0U) {
        return 0u; /* 队列里还有消息不许删 */
    }
    vQueueDelete(*b);
    return 1u;
}

uint32_t
lwesp_sys_mbox_put(lwesp_sys_mbox_t* b, void* m) {
    uint32_t t = (uint32_t)xTaskGetTickCount();

    (void)xQueueSend(*b, &m, portMAX_DELAY);
    return (uint32_t)(((uint32_t)xTaskGetTickCount() - t) * portTICK_PERIOD_MS);
}

uint32_t
lwesp_sys_mbox_get(lwesp_sys_mbox_t* b, void** m, uint32_t timeout) {
    uint32_t t;
    TickType_t ticks = (timeout != 0u) ? pdMS_TO_TICKS(timeout) : portMAX_DELAY;

    t = (uint32_t)xTaskGetTickCount();
    if (xQueueReceive(*b, m, ticks) == pdPASS) {
        return (uint32_t)(((uint32_t)xTaskGetTickCount() - t) * portTICK_PERIOD_MS);
    }
    return LWESP_SYS_TIMEOUT;
}

uint8_t
lwesp_sys_mbox_putnow(lwesp_sys_mbox_t* b, void* m) {
    BaseType_t in_isr = (xPortIsInsideInterrupt() == pdTRUE) ? pdTRUE : pdFALSE;

    if (in_isr == pdTRUE) {
        BaseType_t hpw = pdFALSE;
        return (xQueueSendFromISR(*b, &m, &hpw) == pdPASS) ? 1u : 0u;
    }
    return (xQueueSend(*b, &m, 0) == pdPASS) ? 1u : 0u;
}

uint8_t
lwesp_sys_mbox_getnow(lwesp_sys_mbox_t* b, void** m) {
    return (xQueueReceive(*b, m, 0) == pdPASS) ? 1u : 0u;
}

uint8_t
lwesp_sys_mbox_isvalid(lwesp_sys_mbox_t* b) {
    return (b != NULL && *b != NULL) ? 1u : 0u;
}

uint8_t
lwesp_sys_mbox_invalid(lwesp_sys_mbox_t* b) {
    *b = LWESP_SYS_MBOX_NULL;
    return 1u;
}

uint8_t
lwesp_sys_thread_create(lwesp_sys_thread_t* t, const char* name, lwesp_sys_thread_fn thread_func,
                        void* const arg, size_t stack_size, lwesp_sys_thread_prio_t prio) {
    /* 参数给的是字节数, xTaskCreate 要栈深度 (字) */
    return (xTaskCreate(thread_func, name,
                        (configSTACK_DEPTH_TYPE)(stack_size / sizeof(StackType_t)),
                        arg, prio, t) == pdPASS)
               ? 1u
               : 0u;
}

uint8_t
lwesp_sys_thread_terminate(lwesp_sys_thread_t* t) {
    vTaskDelete(*t);
    return 1u;
}

uint8_t
lwesp_sys_thread_yield(void) {
    taskYIELD();
    return 1u;
}

#endif /* LWESP_CFG_OS && !__DOXYGEN__ */
