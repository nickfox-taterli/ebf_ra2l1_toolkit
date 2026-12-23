#include "stage.h"
#include "board_config.h"
#include "ra_spi.h"
#include "ra_clock.h"

static ra_spi_t spi;
static bool ready;

static sfud_err transfer(const sfud_spi *bus, const uint8_t *tx, size_t tx_len,
                         uint8_t *rx, size_t rx_len)
{
    (void)bus;
    ra_pin_write(BOARD_FLASH_CS_PIN, false);
    ra_status_t st = ra_spi_transfer(&spi, tx, NULL, tx_len);
    if (st == RA_OK && rx_len) st = ra_spi_transfer(&spi, NULL, rx, rx_len);
    ra_pin_write(BOARD_FLASH_CS_PIN, true);
    return st == RA_OK ? SFUD_SUCCESS : SFUD_ERR_TIMEOUT;
}

static bool setup_spi(void)
{
    static const ra_pin_cfg_t pins[] = {
        { .pin = BOARD_FLASH_CS_PIN, .dir_out = true, .level = true },
        { .pin = BOARD_FLASH_CLK_PIN, .psel = RA_PSEL_SPI, .dir_out = true },
        { .pin = BOARD_FLASH_MOSI_PIN, .psel = RA_PSEL_SPI, .dir_out = true },
        { .pin = BOARD_FLASH_MISO_PIN, .psel = RA_PSEL_SPI },
    };

    if (ready) return true;
    for (unsigned i = 0; i < sizeof(pins) / sizeof(*pins); i++) {
        if (ra_pin_cfg(&pins[i]) != RA_OK) return false;
    }
    if (ra_spi_init(&spi, BOARD_FLASH_SPI_CH, 12000000u, RA_SPI_MODE0) != RA_OK) return false;
    uint8_t cmd = 0x9f, id[3];
    if (transfer(NULL, &cmd, 1, id, sizeof(id)) != SFUD_SUCCESS ||
        id[0] != 0xef || id[1] != 0x40 || id[2] != 0x16) return false;
    ready = true;
    return true;
}

#ifdef BOOTLOADER
const sfud_flash *stage_device(void)
{
    /* 固定焊在板上的 W25Q32, 省掉 SFDP 和整张型号表. */
    static const sfud_flash flash = {
        .chip = { .capacity = BOARD_FLASH_SIZE, .write_mode = SFUD_WM_PAGE_256B,
                  .erase_gran = BOARD_FLASH_SECTOR_SIZE, .erase_gran_cmd = 0x20 },
        .spi.wr = transfer, .retry.times = 200000, .init_ok = true,
    };
    return setup_spi() ? &flash : NULL;
}
#else
/* SPI0 在排针和板载 Flash 之间切换. 片选一直拉高, 先断开原脚,
 * 不能让两个 MISO 同时接到同一个输入. */
void stage_disconnect(void)
{
    ra_pin_cfg(&(ra_pin_cfg_t){.pin = BOARD_FLASH_CS_PIN, .dir_out = true, .level = true});
    ra_module_clock('B', 19, false);
    R_SPI0->SPCR = 0;
    ra_pin_cfg(&(ra_pin_cfg_t){.pin = BOARD_FLASH_CLK_PIN});
    ra_pin_cfg(&(ra_pin_cfg_t){.pin = BOARD_FLASH_MOSI_PIN});
    ra_pin_cfg(&(ra_pin_cfg_t){.pin = BOARD_FLASH_MISO_PIN});
    ready = false;
}

bool stage_reconnect(void)
{
    return setup_spi();
}

/* APP 保留完整探测. SPI0 和 SFUD 都由同一个任务串行访问. */
sfud_err sfud_spi_port_init(sfud_flash *flash)
{
    if (!setup_spi()) return SFUD_ERR_NOT_FOUND;
    flash->spi.wr = transfer;
    flash->retry.times = 200000;
    return SFUD_SUCCESS;
}

const sfud_flash *stage_device(void)
{
    static const sfud_flash *dev;
    if (!dev && sfud_init() == SFUD_SUCCESS) {
        const sfud_flash *f = sfud_get_device(SFUD_W25Q32JV_DEVICE_INDEX);
        if (f && f->chip.capacity == BOARD_FLASH_SIZE &&
            f->chip.erase_gran == BOARD_FLASH_SECTOR_SIZE && f->chip.write_mode == SFUD_WM_PAGE_256B) {
            dev = f;
        }
    }
    return dev;
}
#endif
