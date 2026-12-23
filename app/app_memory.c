#include "recorder.h"
#include "app_memory.h"
#include "FreeRTOS.h"
#include "task.h"
#include "can.h"
#include "rs485.h"
#include <string.h>

/* 给 heap_4 的块头, 对齐和系统临时分配一起留 1 KiB. */
#define BUFFER_MARGIN 1024u

void *app_buffer_alloc(size_t bytes)
{
    HeapStats_t heap;
    void *buffer = NULL;

    if (!bytes || bytes > configTOTAL_HEAP_SIZE) {
        return NULL;
    }

    /* heap_4 的块头是一个指针和一个 size_t, 块头和数据各自向上对齐.
     * 另一个外设还在用时, 刚归还的块可能刚好够原样申请回来.
     * 余量只从总空闲量里扣, 不要求它紧挨着这块缓冲. */
    const size_t mask = portBYTE_ALIGNMENT_MASK;
    const size_t header = (sizeof(void *) + sizeof(size_t) + mask) & ~mask;
    const size_t block = header + ((bytes + mask) & ~mask);

    /* 系统对象分配失败会触发救援复位. 可选功能先看最大连续块,
     * 空间不够就让上位机停掉闲置功能再试. 检查到申请之间不切任务,
     * 中断照常工作. heap_4 自己的调度锁可以嵌套. */
    vTaskSuspendAll();
    vPortGetHeapStats(&heap);
    if (heap.xAvailableHeapSpaceInBytes >= bytes + BUFFER_MARGIN &&
        heap.xSizeOfLargestFreeBlockInBytes >= block) {
        buffer = pvPortMalloc(bytes);
    }
    xTaskResumeAll();
    return buffer;
}

void app_buffer_free(void *buffer)
{
    vPortFree(buffer);
}

unsigned app_memory_read(uint8_t *out, unsigned extended)
{
    HeapStats_t heap;

    /* heap_4 先遍历空闲链表, 再取计数器. 避免 WiFi 任务在两次读取之间分配内存. */
    vTaskSuspendAll();
    vPortGetHeapStats(&heap);
    xTaskResumeAll();

    /* 协议字段都用小端 u32. 栈水位原本以 StackType_t 为单位, 这里也换成字节.
     * 应答起点可能没对齐, 别把 out 直接当成 uint32_t 数组写. */
    const uint32_t fields[] = {
        configTOTAL_HEAP_SIZE,
        heap.xAvailableHeapSpaceInBytes,
        heap.xMinimumEverFreeBytesRemaining,
        heap.xSizeOfLargestFreeBlockInBytes,
        heap.xNumberOfFreeBlocks,
        heap.xNumberOfSuccessfulAllocations,
        heap.xNumberOfSuccessfulFrees,
        uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t),
        can_buffer_bytes(),
        rs485_buffer_bytes(),
        ttl_buffer_bytes(),
        recorder_bytes(),
    };
    /* 老版空请求仍返回原来的 40 字节. */
    unsigned length = extended ? sizeof(fields) : 40;
    memcpy(out, fields, length);
    return length;
}
