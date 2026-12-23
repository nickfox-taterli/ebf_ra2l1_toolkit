#ifndef APP_CAN_H
#define APP_CAN_H

#include <stdbool.h>
#include <stdint.h>

enum {
    CAN_OPEN = 0x20,
    CAN_CLOSE,
    CAN_STATUS,
    CAN_READ,
    CAN_SEND,
    CAN_JOB,
    CAN_CONFIG,
};

#define CAN_JOBS 6
#define CAN_BATCH 10

/* key 的 bit31 是扩展帧, bit30 是远程帧, ID 始终右对齐. */
typedef struct {
    uint32_t key;
    uint8_t dlc;
    uint8_t data[8];
    uint8_t reserved[3];
} can_frame_t;

/* 主机用 ticks * clocks_per_bit / 8 换算微秒, 这样不用在中断里做除法. */
typedef struct {
    uint64_t ticks;
    uint32_t key;
    uint8_t dlc;
    uint8_t tx;
    uint16_t clocks_per_bit;
    uint8_t data[8];
} can_record_t;

typedef struct {
    uint32_t bitrate;
    uint32_t filter;
    uint32_t mask;
    uint16_t timeout_ms;
    uint8_t mode;
    uint8_t depth; /* 0 沿用 256 帧, 也能选 64 或 128 帧. */
} can_config_t;

typedef struct {
    can_frame_t frame;
    uint32_t period_ms;
    uint32_t count;
    uint32_t step;
    uint32_t match;
} can_job_t;

typedef struct {
    can_config_t config;
    can_job_t job[CAN_JOBS];
} can_profile_t;

_Static_assert(sizeof(can_profile_t) == 208 && sizeof(can_record_t) == 24, "CAN wire format");

unsigned can_buffer_bytes(void);
uint8_t can_command(unsigned cmd, const uint8_t *data, unsigned n, uint8_t *out, unsigned *size);

#endif
