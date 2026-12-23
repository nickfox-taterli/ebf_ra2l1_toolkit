#ifndef UPDATE_PROTOCOL_H
#define UPDATE_PROTOCOL_H
#include "firmware.h"
#include "ra_sci.h"

#define FRAME_HEADER 9u
#define FRAME_MAX (FRAME_HEADER + BLOCK_SIZE + 4u)
#ifdef BOOTLOADER
#define REPLY_MAX (FRAME_HEADER + 1u + 26u + 4u)
#else
#define REPLY_MAX (FRAME_HEADER + 1u + 262u + 4u)
#endif
enum {
    OK,
    BAD_CRC,
    INVALID,
    ORDER,
    IO_ERROR,
    BUSY,
};

#define NO_RESET 0xffu

enum {
    LINK_SERIAL = 1,
    LINK_WIFI,
};

enum {
    CMD_INFO = 1,
    CMD_ENTER,
    CMD_BEGIN,
    CMD_DATA,
    CMD_INSTALL,
    CMD_RUN,
    CMD_WIFI,
    CMD_ESP_INFO,
    CMD_ESP_READ,
    CMD_ESP_WRITE,
    CMD_ESP_ERASE,
    CMD_WIFI_OFF,
    CMD_WIFI_JOIN,
    CMD_MEMORY = 0x0e,
    CMD_WIFI_IPV4 = 0x0f,
    CMD_TRANSACTION = 0x2a
};

typedef struct {
    uint8_t bytes[REPLY_MAX];
    uint8_t *wire;
    unsigned size;
    uint8_t reset;
} reply_t;

uint32_t protocol_crc32(const uint8_t *p, size_t n);
bool protocol_init(void);
void protocol_poll(void);
size_t frame_size(const uint8_t *frame);
void protocol_dispatch(unsigned link, const uint8_t *frame, size_t length, reply_t *reply);
#endif
