#include "rules.h"
#include "timing.h"
#include "recorder.h"
#include "instruments.h"
#include "storage.h"
#include "app_memory.h"
#include "board_config.h"
#include "protocol.h"
#include "stage.h"
#include "ra_delay.h"
#include "FreeRTOS.h"
#include "task.h"
#include <string.h>

/* 前 960 个扇区用来追加记录. 每块占两页, 一条消息不跨块,
 * 所以上位机只拿最后几块也能独立解析. */
#define MAGIC 0x31474c52u
#define PAGE BOARD_FLASH_PAGE_SIZE
#define SECTOR BOARD_FLASH_SECTOR_SIZE
#define CAPACITY (BOARD_STAGE_BASE / sizeof(block_t))
#define PER_SECTOR (SECTOR / sizeof(block_t))
#define QUEUE 2048u

typedef struct {
    uint32_t magic;
    uint16_t index;
    uint16_t used;
    uint32_t session;
    uint32_t total;
    uint8_t data[492];
    uint32_t crc;
} block_t;

typedef struct {
    uint8_t source;
    uint8_t flags;
    uint16_t length;
    uint32_t ms;
} event_t;

typedef struct {
    block_t block;
    uint8_t queue[QUEUE];
} writer_t;

_Static_assert(sizeof(block_t) == 2 * PAGE && sizeof(event_t) == 8, "log layout");
_Static_assert(BOARD_STAGE_BASE % SECTOR == 0 && SECTOR % sizeof(block_t) == 0, "log boundary");

static const sfud_flash *flash;
static writer_t *writer;
static volatile uint32_t head;
static volatile uint32_t tail;
static volatile uint32_t dropped;
static volatile uint8_t sources;
static uint32_t since;
static uint32_t blocks;
static uint32_t total;
static uint32_t session;
static bool mounted;
static bool fault;

unsigned recorder_bytes(void)
{
    return writer ? sizeof(*writer) : sample_log_bytes();
}

/* 所有 SPI 操作都在 APP 任务里. 统一在这里限制地址, 不碰升级区. */
static bool read_at(uint32_t addr, void *p, size_t n)
{
    return addr < BOARD_STAGE_BASE && n <= BOARD_STAGE_BASE - addr &&
           sfud_read(flash, addr, n, p) == SFUD_SUCCESS;
}

static bool erase(uint32_t addr)
{
    return addr < BOARD_STAGE_BASE && addr % SECTOR == 0 &&
           sfud_erase(flash, addr, SECTOR) == SFUD_SUCCESS;
}

static bool valid(const block_t *b, unsigned i)
{
    return b->magic == MAGIC && b->index == i && b->used <= sizeof(b->data) &&
           b->crc == protocol_crc32((const uint8_t *)b, sizeof(*b) - 4);
}

static bool mount_log(void)
{
    if (mounted) {
        return true;
    }
    flash = stage_device();
    if (!flash) {
        return false;
    }

    /* 扫每扇区最后一块的头, 找到第一个没写满的扇区.
     * 上一扇区的末块也要验 CRC, 防止它刚写一半就断电. */
    unsigned first = 0;
    while (first < CAPACITY) {
        uint32_t tag;
        if (!read_at((first + PER_SECTOR - 1) * sizeof(block_t), &tag, sizeof(tag))) {
            return false;
        }
        if (tag != MAGIC) {
            break;
        }
        first += PER_SECTOR;
    }
    if (first) {
        first -= PER_SECTOR;
    }
    total = 0;
    session = 0;
    for (blocks = first; blocks < CAPACITY; blocks++) {
        block_t b;
        if (!read_at(blocks * sizeof(b), &b, sizeof(b))) {
            return false;
        }
        if (b.magic == UINT32_MAX) {
            break;
        }
        if (!valid(&b, blocks)) {
            /* 留住前面可导出的数据, 不在半写的块上继续编程. */
            fault = true;
            break;
        }
        total = b.total;
        session = b.session;
    }
    mounted = true;
    return true;
}

/* 两个生产端分别是 CAN 中断和 APP 任务. 只保护整条消息入队,
 * 不在中断里写 Flash, 也不占用上位机实时读取的队列. */
static void enqueue(const void *p, unsigned n)
{
    unsigned offset = head % QUEUE;
    unsigned first = n < QUEUE - offset ? n : QUEUE - offset;
    memcpy(writer->queue + offset, p, first);
    memcpy(writer->queue, (const uint8_t *)p + first, n - first);
    head += n;
}

void recorder_put(uint8_t source, uint8_t flags, const void *data, unsigned n)
{
    rule_event(source, flags, data, n);
    if (!(sources & (1u << (source - 1)))) {
        return;
    }
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    event_t e = {source, flags, n, xTaskGetTickCountFromISR()};
    if (n > 256 || head - tail + sizeof(e) + n > QUEUE) {
        dropped++;
    } else {
        enqueue(&e, sizeof(e));
        enqueue(data, n);
    }
    __set_PRIMASK(mask);
}

static void copy_queue(void *p, unsigned n)
{
    unsigned offset = tail % QUEUE;
    unsigned first = n < QUEUE - offset ? n : QUEUE - offset;
    memcpy(p, writer->queue + offset, first);
    memcpy((uint8_t *)p + first, writer->queue, n - first);
}

static void release(void)
{
    sources = 0;
    __DMB();
    app_buffer_free(writer);
    writer = NULL;
}

static bool commit(block_t *b)
{
    if (!b->used) {
        return true;
    }
    uint32_t addr = blocks * sizeof(*b);
    if (blocks >= CAPACITY) {
        return false;
    }

    /* 先擦下一扇区, 再提交本扇区末块. 这样逻辑清空只要擦首扇区,
     * 每次复位扫描都能在旧数据前遇到空白块. */
    uint32_t next = addr + sizeof(*b);
    if (next < BOARD_STAGE_BASE && next % SECTOR == 0 && !erase(next)) {
        return false;
    }
    b->magic = MAGIC;
    b->session = session;
    b->index = blocks;
    b->crc = protocol_crc32((const uint8_t *)b, sizeof(*b) - 4);
    if (sfud_write(flash, addr, sizeof(*b), (const uint8_t *)b) != SFUD_SUCCESS) {
        return false;
    }

    uint8_t check[PAGE];
    for (unsigned pos = 0; pos < sizeof(*b); pos += PAGE) {
        if (!read_at(addr + pos, check, PAGE) || memcmp(check, (uint8_t *)b + pos, PAGE)) {
            return false;
        }
    }
    blocks++;
    total = b->total;
    b->used = 0;
    memset(b->data, 0xff, sizeof(b->data));
    return true;
}

static void drain(bool stop)
{
    block_t *b = &writer->block;
    while (tail != head) {
        event_t e;
        copy_queue(&e, sizeof(e));
        unsigned n = sizeof(e) + e.length;
        if (b->used + n > sizeof(b->data)) {
            if (!commit(b)) {
                fault = true;
            }
            /* 一轮最多提交一块, 让主任务有机会处理串口和 WiFi. */
            if (!stop || fault || blocks == CAPACITY) {
                break;
            }
        }
        if (!b->used) {
            since = ra_millis();
        }
        copy_queue(b->data + b->used, n);
        b->used += n;
        b->total++;
        tail += n;
    }

    if (!fault && b->used && (stop || ra_timeout(since, 250))) {
        fault = !commit(b);
    }
    if (stop || fault || blocks == CAPACITY) {
        sources = 0;
        /* 记下写满或写失败时没能落盘的消息数. */
        dropped += b->total - total;
        while (tail != head) {
            event_t e;
            copy_queue(&e, sizeof(e));
            tail += sizeof(e) + e.length;
            dropped++;
        }
        release();
    }
}

void recorder_poll(void)
{
    if (writer) {
        drain(false);
    }
}

bool recorder_stop(void)
{
    if (sources == 16 || sources == 32) {
        return sample_log_stop();
    }
    if (!writer) {
        return true;
    }
    sources = 0;
    drain(true);
    return !fault;
}

static uint8_t start(uint8_t mask)
{
    if (!mask || (mask & 0xf0)) {
        return INVALID;
    }
    if (sources || blocks == CAPACITY) {
        return BUSY;
    }
    if (fault) {
        return IO_ERROR;
    }
    writer = app_buffer_alloc(sizeof(*writer));
    if (!writer) {
        return BUSY;
    }
    memset(&writer->block, 0xff, sizeof(writer->block));
    writer->block.used = 0;
    writer->block.total = total;
    session = blocks + 1;
    head = tail = dropped = 0;
    __DMB();
    sources = mask;
    return OK;
}

/* ADC 独占一段记录. 一个块只装一条, 留下采样序号和实际频率,
 * 即使只读中间一个块, 也能还原那一段的相对时间和电压. */
bool recorder_adc_write(const uint8_t *pins, unsigned lanes, unsigned reference, unsigned hz,
                        unsigned index, const uint16_t *values, unsigned stride, unsigned count)
{
    unsigned prefix = lanes > 1 ? 16 : 12;
    unsigned bytes = count * lanes * 2;
    if (sources != 16 || prefix + bytes > 484 || !count) {
        return false;
    }
    block_t b;
    memset(&b, 0xff, sizeof(b));
    event_t e = {SOURCE_ADC, 0, prefix + bytes, ra_millis()};
    b.used = sizeof(e) + e.length;
    b.total = total + 1;
    memcpy(b.data, &e, sizeof(e));
    b.data[8] = pins[0];
    b.data[9] = lanes > 1 ? lanes : 0;
    memcpy(b.data + 10, &reference, 2);
    memcpy(b.data + 12, &hz, 4);
    memcpy(b.data + 16, &index, 4);
    if (lanes > 1) {
        memcpy(b.data + 20, pins, lanes);
    }
    for (unsigned i = 0; i < lanes; i++) {
        memcpy(b.data + 8 + prefix + 2 * count * i, values + stride * i, count * 2);
    }
    if (!commit(&b)) {
        fault = true;
        return false;
    }
    return true;
}

bool recorder_logic_write(const logic_block_t *data)
{
    _Static_assert(sizeof(*data) == 484, "logic block layout");
    unsigned bytes = (data->count * data->lanes + 7u) / 8u;
    if (sources != 32 || !bytes || bytes > sizeof(data->bits)) {
        return false;
    }
    block_t b;
    memset(&b, 0xff, sizeof(b));
    event_t e = {SOURCE_LOGIC, 0, sizeof(*data) - sizeof(data->bits) + bytes, ra_millis()};
    b.used = sizeof(e) + e.length;
    b.total = total + 1;
    memcpy(b.data, &e, sizeof(e));
    memcpy(b.data + sizeof(e), data, e.length);
    if (!commit(&b)) {
        fault = true;
        return false;
    }
    return true;
}

void recorder_sample_end(bool error)
{
    if (error) {
        dropped++;
    }
    sources = 0;
}

uint8_t recorder_command(unsigned cmd, const uint8_t *data, unsigned n, uint8_t *out, unsigned *size)
{
    if (cmd == LOG_HISTORY) {
        return history_command(data, n, out, size);
    }
    if (spi_target_active() && (!mounted || n || (cmd != LOG_STATUS && cmd != LOG_ADC && cmd != LOG_LOGIC))) {
        return BUSY;
    }
    if (!mount_log()) {
        return IO_ERROR;
    }
    if (cmd == LOG_ADC || cmd == LOG_LOGIC) {
        if (n > 1 && (sources || fault || blocks == CAPACITY)) {
            return fault ? IO_ERROR : BUSY;
        }
        unsigned free_blocks = CAPACITY - blocks;
        uint8_t err = cmd == LOG_LOGIC
            ? logic_log_command(data, n, out, size, free_blocks)
            : adc_log_command(data, n, out, size, free_blocks * ADC_BLOCK_POINTS);
        if (!err && n > 1) {
            session = blocks + 1;
            dropped = 0;
            sources = cmd == LOG_LOGIC ? 32 : 16;
        }
        return err;
    }
    if (cmd == LOG_START && n == 1) {
        return start(data[0]);
    }
    if (cmd == LOG_STOP && !n) {
        return recorder_stop() ? OK : IO_ERROR;
    }
    if (cmd == LOG_CLEAR && n == 4 && !memcmp(data, "CLR!", 4)) {
        if (sources) {
            return BUSY;
        }
        if (!erase(0)) {
            return IO_ERROR;
        }
        fault = false;
        blocks = total = dropped = session = 0;
        return OK;
    }
    if (cmd == LOG_STATUS && !n) {
        const uint32_t status[] = {
            sources, blocks, CAPACITY, total, dropped, session, fault, recorder_bytes(),
            writer ? head - tail + writer->block.used : 0,
        };
        memcpy(out, status, sizeof(status));
        *size += sizeof(status);
        return OK;
    }
    if (cmd == LOG_READ && n == 2) {
        unsigned page = data[0] | (data[1] << 8);
        if (page >= blocks * 2) {
            return INVALID;
        }
        if (!read_at(page * PAGE, out, PAGE)) {
            return IO_ERROR;
        }
        *size += PAGE;
        return OK;
    }
    return INVALID;
}
