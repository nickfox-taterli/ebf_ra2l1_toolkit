#ifndef FIRMWARE_H
#define FIRMWARE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define APP_BASE        0x6000u
#define APP_LIMIT       0x40000u
#define APP_CAPACITY    (APP_LIMIT - APP_BASE)
#define BLOCK_SIZE      2048u
#define HEADER_OFFSET   192u
#define IMAGE_MAGIC     0x31413252u
#define BOARD_ID        0x2A11AB01u
#define COMMIT_WORD     0x54494d43u
#define APP_HEADER      ((const image_header_t *)(APP_BASE + HEADER_OFFSET))

/* 固定小端布局. 前 44 字节连同向量表和正文一起认证, 最后一个字单独提交. */
typedef struct {
    uint32_t magic;
    uint16_t format;
    uint16_t flags;
    uint32_t board;
    uint32_t version;
    uint32_t address;
    uint32_t length;
    uint32_t timestamp;
    uint32_t reserved[4];
    uint8_t tag[16];
    uint32_t commit;
} image_header_t;
_Static_assert(sizeof(image_header_t) == 64 && offsetof(image_header_t, tag) == 44, "image_header");

enum { BOOT_NORMAL, BOOT_RESCUE, BOOT_INSTALL };
enum { RESULT_NONE, RESULT_OK, RESULT_BAD_IMAGE, RESULT_FLASH, RESULT_STORAGE };
void firmware_reset(uint32_t request) __attribute__((noreturn));
uint32_t firmware_take_request(void);
void firmware_set_result(uint32_t result);
uint32_t firmware_result(void);

#endif
