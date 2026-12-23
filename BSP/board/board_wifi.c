#include "board_wifi.h"
#include "board_config.h"
#include "ra_gpio.h"

static ra_sci_t s_sci;
static bool s_ready;

ra_status_t board_wifi_init(void)
{
    static const ra_pin_cfg_t pins[] = {
        { .pin = BOARD_WIFI_TX_PIN, .psel = RA_PSEL_SCI_A, .dir_out = true, .level = true },
        { .pin = BOARD_WIFI_RX_PIN, .psel = RA_PSEL_SCI_A, .dir_out = false },
    };
    ra_status_t st;

    if (s_ready) {
        return RA_OK;
    }
    board_wifi_set_reset(false); /* 复位脚平时拉高 */
    for (size_t i = 0; i < (sizeof(pins) / sizeof(pins[0])); i++) {
        st = ra_pin_cfg(&pins[i]);
        if (st != RA_OK) return st;
    }
    st = ra_sci_init(&s_sci, BOARD_WIFI_SCI_CH, BOARD_WIFI_BAUD, true);
    if (st != RA_OK) {
        return st;
    }
    s_ready    = true;
    return RA_OK;
}

void board_wifi_set_reset(bool assert)
{
    ra_pin_cfg_t cfg = {
        .pin = BOARD_WIFI_RST_PIN,
        .psel = RA_PSEL_GPIO,
        .dir_out = true,
        .level = !assert, /* 低有效 */
    };
    (void)ra_pin_cfg(&cfg);
}

ra_sci_t *board_wifi_uart(void)
{
    return &s_sci;
}
