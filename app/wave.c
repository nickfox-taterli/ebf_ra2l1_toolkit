#include "timing.h"
#include "lab.h"
#include "protocol.h"
#include "app_memory.h"
#include "ra_dtc.h"
#include "ra_clock.h"
#include <string.h>

/* GPT9 只触发内部事件, 不去碰和 SPI Flash 复用的 GTIOC9A/B.
 * DTC 在一段短表上循环, 每个采样点无需 CPU 介入. */
typedef struct {
    ra_dtc_info_t info;
    int irq;
    uint32_t rate;
    uint16_t count;
    uint16_t values[];
} wave_t;

static wave_t *wave;

bool wave_running(void)
{
    return wave != NULL;
}

static void unexpected(void *context)
{
    wave_t *w = context;
    R_GPT9->GTCR = 0;
    ra_irq_clear(w->irq);
}

static void release_wave(void)
{
    R_GPT9->GTCR = 0;
    ra_irq_detach(wave->irq);
    app_buffer_free(wave);
    wave = NULL;
    lab_dac(UINT16_MAX);
}

static uint8_t play(const uint8_t *p, unsigned n)
{
    if (wave) {
        return BUSY;
    }
    if (n < 8 || n > 516 || (n & 1)) {
        return INVALID;
    }
    uint32_t rate;
    memcpy(&rate, p, 4);
    if (!rate || rate > 20000) {
        return INVALID;
    }
    for (unsigned i = 5; i < n; i += 2) {
        if (p[i] >= 16) {
            return INVALID;
        }
    }
    wave_t *w = app_buffer_alloc(sizeof(*w) + n - 4);
    if (!w) {
        return BUSY;
    }
    w->count = (n - 4) / 2;
    memcpy(w->values, p + 4, n - 4);
    w->irq = ra_irq_attach(RA_EVT_GPT9_OVF, unexpected, w, 2);
    if (w->irq < 0 || lab_dac(w->values[w->count - 1]) != OK) {
        ra_irq_detach(w->irq);
        app_buffer_free(w);
        return BUSY;
    }
    wave = w;
    ra_module_clock('D', 6, false);
    R_GPT9->GTWP = 0xa500;
    R_GPT9->GTCR = 0;
    R_GPT9->GTUDDTYC = 1;
    R_GPT9->GTCNT = 0;
    R_GPT9->GTST = 0;
    uint32_t ticks;
    unsigned scale = timer_divider(rate, true, &ticks);
    uint32_t clock = RA_CLK_PCLKD_HZ >> (2 * scale);
    w->rate = (clock + ticks / 2) / ticks;
    R_GPT9->GTPR = ticks - 1;
    const ra_dtc_xfer_t x = {
        .mode = RA_DTC_MODE_REPEAT,
        .size = RA_DTC_SIZE_HALFWORD,
        .src = w->values,
        .src_addr = RA_DTC_ADDR_INC,
        .src_is_repeat = true,
        .dst = (void *)&R_DAC->DADR[0],
        .count = w->count,
    };
    if (ra_dtc_setup(w->irq, &w->info, &x, 1) != RA_OK || ra_dtc_enable(w->irq) != RA_OK) {
        release_wave();
        return IO_ERROR;
    }
    R_GPT9->GTCR = (scale << 24) | 1;
    return OK;
}

uint8_t wave_command(const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    if (n == 1 && !p[0]) {
        if (wave) {
            release_wave();
        }
    } else if (n) {
        uint8_t error = play(p, n);
        if (error) {
            return error;
        }
    }
    uint32_t state[] = {
        wave ? wave->rate : 0,
        wave ? wave->count : 0,
        wave ? ra_dtc_remaining(&wave->info) : 0,
    };
    memcpy(out, state, sizeof(state));
    *size += sizeof(state);
    return OK;
}
