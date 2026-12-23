#include "rules.h"
#include "lab.h"
#include "storage.h"
#include "timing.h"
#include "buses.h"
#include "pins.h"
#include "protocol.h"
#include "ra_clock.h"
#include "ra_delay.h"
#include "ra_gpio.h"
#include "FreeRTOS.h"
#include "task.h"
#include <string.h>

#define BUZZER RA_PIN(4, 6)
#define DA0 RA_PIN(0, 14)
static volatile uint16_t beep_left;

/* 这几位只由 APP 任务修改, 打包后不挤占原来的 FreeRTOS 堆. */
static struct {
    uint8_t lights : 3;
    bool held_by_rule : 1;
    bool dac_on : 1;
} panel;

void lab_init(void)
{
    /* 板上的三颗灯是低电平亮. KEY1 只读, 保留上电救援的接法. */
    for (unsigned i = 0; i < 3; i++) {
        ra_pin_cfg(&(ra_pin_cfg_t){.pin = RA_PIN(4, 3 + i), .dir_out = true, .level = true});
    }
    ra_pin_cfg(&(ra_pin_cfg_t){.pin = BUZZER, .dir_out = true});
    ra_pin_cfg(&(ra_pin_cfg_t){.pin = RA_PIN(0, 1)});
    ra_pin_cfg(&(ra_pin_cfg_t){.pin = RA_PIN(0, 2)});
    ra_pin_cfg(&(ra_pin_cfg_t){.pin = RA_PIN(0, 0), .analog = true});
    ra_module_clock('D', 16, false);
    ra_delay_us(10);
}

void lab_tick(void)
{
    /* 到点关蜂鸣器不依赖网页, 就算正在写 Flash 也能按时结束. */
    if (beep_left && beep_left != UINT16_MAX && !--beep_left) {
        ra_pin_write(BUZZER, false);
    }
}

void lab_lights(unsigned mask, unsigned value)
{
    panel.lights = (panel.lights & ~mask) | (value & mask);
    for (unsigned i = 0; i < 3; i++) {
        ra_pin_write(RA_PIN(4, 3 + i), !(panel.lights & (1u << i)));
    }
}

/* 老的四字节命令中 FFFF 表示只改灯. 额外带 01 才是持续鸣响,
 * 旧固件也会拒绝这种长度, 避免对新命令误报成功. */
bool lab_board_valid(const uint8_t *p, unsigned n)
{
    return (n == 4 || (n == 5 && p[4] == 1 && p[2] == 255 && p[3] == 255)) &&
           p[0] <= 7 && p[1] <= 7;
}

static void buzzer_set(uint16_t ms, bool from_rule)
{
    taskENTER_CRITICAL();
    beep_left = ms;
    panel.held_by_rule = from_rule && ms == UINT16_MAX;
    ra_pin_write(BUZZER, ms != 0);
    taskEXIT_CRITICAL();
}

void lab_board_set(const uint8_t *p, unsigned n, bool from_rule)
{
    lab_lights(p[0], p[1]);
    uint16_t ms = p[2] | (p[3] << 8);
    if (ms != UINT16_MAX || n == 5) {
        buzzer_set(ms, from_rule);
    }
}

void lab_rule_mute(void)
{
    /* 规则退出只收回自己打开的持续鸣响. 手动接管和短提示音不受影响. */
    if (panel.held_by_rule) {
        buzzer_set(0, false);
    }
}

/* P000 接电位器. P003 到 P015 并非都按脚号顺排, 见 TRM 附录 A. */
static int adc_channel(uint8_t pin)
{
    static const int8_t port0[] = {0,-1,-1,3,4,11,12,13,14,-1,5,6,7,8,9,10};
    if (pin < sizeof(port0)) {
        return port0[pin];
    }
    return pin == 0x53 ? 19 : pin == 0x54 ? 20 : -1;
}

bool lab_adc_valid(uint8_t pin)
{
    return adc_channel(pin) >= 0;
}

uint8_t lab_adc_select(uint8_t pin, unsigned *selected)
{
    int channel = adc_channel(pin);
    if (channel < 0) {
        return INVALID;
    }
    /* DA0 和 AN009 共用 P014. 回读 DAC 时保持模拟模式, 不切回 GPIO. */
    bool borrow = pin && !(pin == DA0 && panel.dac_on);
    if (borrow) {
        if (!pins_take(pin, PIN_BUS)) {
            return BUSY;
        }
        ra_pin_cfg(&(ra_pin_cfg_t){.pin = pin, .analog = true});
    }
    R_ADC0->ADANSA[0] = (uint16_t)(1u << channel);
    R_ADC0->ADANSA[1] = (1u << channel) >> 16;
    if (channel < 16) {
        R_ADC0->ADSSTR[channel] = 128;
    } else {
        R_ADC0->ADSSTRL = 128;
    }

    *selected = channel;
    return OK;
}

static bool convert(void)
{
    R_ADC0->ADCSR = 0x8000;
    unsigned guard = 10000;
    while ((R_ADC0->ADCSR & 0x8000) && --guard) {
    }
    return guard != 0;
}

/* 一次选齐, 两次扫描, 保留第二次. 每路有自己的结果寄存器,
 * 硬件按通道号转换, 回包仍按用户勾选的顺序. 重复的脚只借一次. */
static uint8_t sample_group(const uint8_t *pins, unsigned count, uint8_t *out)
{
    if (timing_adc_busy()) {
        return BUSY;
    }
    uint32_t mask = 0;
    uint8_t status = OK;
    unsigned i;
    for (i = 0; i < count; i++) {
        int ch = adc_channel(pins[i]);
        if (ch < 0) {
            status = INVALID;
            break;
        }
        if (!(mask & (1u << ch))) {
            unsigned selected;
            status = lab_adc_select(pins[i], &selected);
            if (status) {
                break;
            }
            mask |= 1u << selected;
        }
    }
    if (!status) {
        R_ADC0->ADANSA[0] = mask;
        R_ADC0->ADANSA[1] = mask >> 16;
        if (convert() && convert()) {
            for (unsigned j = 0; j < count; j++) {
                uint16_t v = R_ADC0->ADDR[adc_channel(pins[j])];
                memcpy(out + 2 * j, &v, 2);
            }
        } else {
            status = IO_ERROR;
        }
    }
    while (i) {
        uint8_t pin = pins[--i];
        uint32_t bit = 1u << adc_channel(pin);
        if (mask & bit) {
            pins_give(pin, PIN_BUS);
            mask &= ~bit;
        }
    }
    return status;
}

uint8_t lab_sample(uint8_t pin, uint16_t *result)
{
    return sample_group(&pin, 1, (uint8_t *)result);
}

/* TRM 30.3.2.3 和 32.3. 内部两路要单独转换, ADCLK 为 48 MHz,
 * 255 周期略大于 5 us. 留下原始码, 上位机可换用实测的 AVCC. */
static uint8_t thermal(uint8_t *out, unsigned *size)
{
    if (timing_adc_busy()) {
        return BUSY;
    }
    uint16_t data[3] = {0, 0, R_TSN->TSCDR & 0xfff};
    R_ADC0->ADANSA[0] = 0;
    R_ADC0->ADANSA[1] = 0;
    R_ADC0->ADSSTRT = 255;
    R_ADC0->ADSSTRO = 255;
    for (unsigned ch = 0; ch < 2; ch++) {
        R_ADC0->ADEXICR = ch ? R_ADC0_ADEXICR_OCSA_Msk : R_ADC0_ADEXICR_TSSA_Msk;
        ra_delay_us(10);
        uint32_t sum = 0;
        for (unsigned i = 0; i <= 16; i++) {
            if (!convert()) {
                R_ADC0->ADEXICR = 0;
                return IO_ERROR;
            }
            if (i) {
                sum += ch ? R_ADC0->ADOCDR : R_ADC0->ADTSDR;
            }
        }
        R_ADC0->ADEXICR = 0;
        data[ch] = (sum + 8) / 16;
    }
    memcpy(out, data, sizeof(data));
    *size += sizeof(data);
    return OK;
}

uint8_t lab_dac(unsigned code)
{
    if (code == UINT16_MAX) {
        if (panel.dac_on) {
            R_DAC->DACR = 0x1f;
            R_DAC->DAVREFCR = 0;
            pins_give(DA0, PIN_DAC);
            panel.dac_on = false;
        }
        return OK;
    }
    if (code > 4095) {
        return INVALID;
    }
    if (!panel.dac_on) {
        if (!pins_take(DA0, PIN_DAC)) {
            return BUSY;
        }
        ra_module_clock('D', 20, false);
        ra_pin_cfg(&(ra_pin_cfg_t){.pin = DA0, .analog = true});
        R_DAC->DAVREFCR = 1;
        ra_delay_us(10);
        panel.dac_on = true;
    }
    R_DAC->DADR[0] = code;
    R_DAC->DACR = 0x5f;
    ra_delay_us(30);
    return OK;
}

void lab_poll(void)
{
    timing_poll();
    rule_poll();
}

uint8_t lab_command(unsigned cmd, const uint8_t *p, unsigned n, uint8_t *out, unsigned *size)
{
    if (cmd == LAB_BOARD) {
        if (n) {
            if (!lab_board_valid(p, n)) {
                return INVALID;
            }
            lab_board_set(p, n, false);
        }
        uint16_t state[] = {
            panel.lights, (!ra_pin_read(1)) | (!ra_pin_read(2) << 1),
            beep_left, ra_pin_read(BUZZER), panel.dac_on ? R_DAC->DADR[0] : UINT16_MAX,
            (!ra_pin_read(0x43)) | (!ra_pin_read(0x44) << 1) | (!ra_pin_read(0x45) << 2),
        };
        memcpy(out, state, sizeof(state));
        *size += sizeof(state);
        return OK;
    }
    if (cmd == LAB_THERMAL && !n) {
        return thermal(out, size);
    }
    if (cmd == LAB_ADC && n && n <= 16) {
        uint8_t status = sample_group(p, n, out);
        if (!status) {
            *size += 2 * n;
        }
        return status;
    }
    if (timing_adc_busy() && (cmd == LAB_DAC || (cmd == LAB_WAVE && n))) {
        return BUSY;
    }
    if (cmd == LAB_DAC && n == 2) {
        return wave_running() ? BUSY : lab_dac(p[0] | (p[1] << 8));
    }
    if (cmd == LAB_PWM || cmd == LAB_SCOPE) {
        return timing_command(cmd, p, n, out, size);
    }
    if (cmd == LAB_PROFILE || cmd == LAB_STORE) {
        return storage_command(cmd, p, n, out, size);
    }
    if (cmd == LAB_RULE) {
        return rule_command(p, n, out, size);
    }
    if (cmd == LAB_PRESET) {
        return preset_command(p, n, out, size);
    }
    if (cmd == LAB_WAVE) {
        return wave_command(p, n, out, size);
    }
    return bus_command(cmd, p, n, out, size);
}
