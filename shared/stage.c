#include "stage.h"
#include "board_config.h"
#include <string.h>

_Static_assert(APP_CAPACITY <= BOARD_STAGE_SIZE, "stage too small");
_Static_assert(BOARD_FLASH_SECTOR_SIZE % BLOCK_SIZE == 0, "bad chunk size");

bool stage_read(uint32_t offset, void *data, size_t length)
{
    if (offset >= APP_CAPACITY || length > APP_CAPACITY - offset) return false;
    const sfud_flash *dev = stage_device();
    return dev && sfud_read(dev, BOARD_STAGE_BASE + offset, length, data) == SFUD_SUCCESS;
}

bool stage_write(uint32_t offset, const uint8_t *data, size_t length)
{
    if (offset % BLOCK_SIZE || offset >= APP_CAPACITY || !length ||
        length > BLOCK_SIZE || length > APP_CAPACITY - offset) return false;
    const sfud_flash *dev = stage_device();
    if (!dev) return false;
    uint32_t addr = BOARD_STAGE_BASE + offset;
    /* 上层只让顺序块进来. 走到新扇区再擦, 避免开头等很久. */
    if (!(addr % BOARD_FLASH_SECTOR_SIZE) &&
        sfud_erase(dev, addr, BOARD_FLASH_SECTOR_SIZE) != SFUD_SUCCESS) return false;
    if (sfud_write(dev, addr, length, data) != SFUD_SUCCESS) return false;

    uint8_t check[BOARD_FLASH_PAGE_SIZE];
    while (length) {
        size_t n = length > sizeof(check) ? sizeof(check) : length;
        if (sfud_read(dev, addr, n, check) != SFUD_SUCCESS || memcmp(data, check, n)) return false;
        data += n;
        addr += n;
        length -= n;
    }
    return true;
}
