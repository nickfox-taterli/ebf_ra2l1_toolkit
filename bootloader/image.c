#include "image.h"
#include "cmac.h"
#include "flash.h"
#include "stage.h"
#include <string.h>

static uint32_t buffer[BLOCK_SIZE / 4];

static bool read_image(bool external, uint32_t offset, size_t n)
{
    if (external) return stage_read(offset, buffer, n);
    memcpy(buffer, (const void *)(APP_BASE + offset), n);
    return true;
}

static bool verify(bool external, uint32_t commit, image_header_t *header)
{
    if (!read_image(external, 0, 256)) return false;
    uint8_t *bytes = (uint8_t *)buffer;
    memcpy(header, bytes + HEADER_OFFSET, sizeof(*header));
    const uint32_t size = header->length;
    if (header->magic != IMAGE_MAGIC || header->format != 1 || header->flags ||
        header->board != BOARD_ID || header->address != APP_BASE ||
        size <= 256 || size > APP_CAPACITY || size % 4 || header->commit != commit) return false;
    uint32_t sp = buffer[0], pc = buffer[1];
    if (sp <= 0x20000000u || sp > 0x20007ff0u || sp % 8 ||
        !(pc & 1u) || pc < APP_BASE + 256 || pc >= APP_BASE + size) return false;

    bool ok = cmac_begin() && cmac_update(bytes, HEADER_OFFSET + offsetof(image_header_t, tag));
    for (uint32_t offset = 256; ok && offset < size; ) {
        size_t n = size - offset < BLOCK_SIZE ? size - offset : BLOCK_SIZE;
        ok = read_image(external, offset, n) && cmac_update(bytes, n);
        offset += n;
    }
    ok = ok && cmac_finish(header->tag);
    cmac_close();
    return ok;
}

bool app_valid(void)
{
    image_header_t header;
    return verify(false, COMMIT_WORD, &header);
}

uint32_t install_image(void)
{
    image_header_t staged, written;
    if (!stage_device()) return RESULT_STORAGE;
    if (!verify(true, COMMIT_WORD, &staged)) return RESULT_BAD_IMAGE;

    /* 先擦第一个块让旧镜像失效. 断电后只要暂存包还在, 就能重新安装. */
    for (uint32_t offset = 0; offset < staged.length; offset += BLOCK_SIZE) {
        size_t n = staged.length - offset;
        if (n > BLOCK_SIZE) n = BLOCK_SIZE;
        memset(buffer, 0xff, sizeof(buffer));
        if (!stage_read(offset, buffer, n)) return RESULT_STORAGE;
        if (!flash_replace_block(APP_BASE + offset, buffer)) return RESULT_FLASH;
    }
    if (!verify(false, UINT32_MAX, &written) ||
        memcmp(staged.tag, written.tag, sizeof(staged.tag)) || !flash_commit()) return RESULT_FLASH;
    return RESULT_OK;
}
