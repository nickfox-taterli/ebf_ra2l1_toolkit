/* RA2L1 的 AES 负责加密, 最后一块按 RFC 4493 处理. */
#include "cmac.h"
#include "R7FA2L1AB.h"
#include "ra_clock.h"

static const uint8_t key[16] =
#include "firmware_key.inc"
;
static uint8_t block[16];
static unsigned used;

static bool ready(uint32_t mask)
{
    for (unsigned i = 0; i < 10000; i++) {
        if (R_AES->AESCMD & mask) return true;
    }
    return false;
}

static void write_words(volatile uint32_t *window, const uint8_t *p)
{
    for (unsigned i = 0; i < 16; i += 4) {
        *window = ((uint32_t)p[i] << 24) | ((uint32_t)p[i + 1] << 16) |
                  ((uint32_t)p[i + 2] << 8) | p[i + 3];
    }
}

static bool encrypt(uint8_t data[16])
{
    if (!ready(R_AES_AESCMD_DWRDY_Msk)) return false;
    write_words(&R_AES->AESDW, data);
    if (!ready(R_AES_AESCMD_DRRDY_Msk)) return false;
    for (unsigned i = 0; i < 16; i += 4) {
        uint32_t w = R_AES->AESDW;
        data[i] = w >> 24;
        data[i + 1] = w >> 16;
        data[i + 2] = w >> 8;
        data[i + 3] = w;
    }
    return true;
}

bool cmac_begin(void)
{
    ra_module_clock('C', 31, false);
    R_AES->AESMOD = 1;
    if (!ready(R_AES_AESCMD_CWRDY_Msk)) return false;
    R_AES->AESCMD = 0; /* AES-128, ECB, 加密 */
    if (!ready(R_AES_AESCMD_KWRDY0_Msk)) return false;
    write_words(&R_AES->AESKW0, key);
    if (!ready(R_AES_AESCMD_CWRDY_Msk)) return false;
    R_AES->AESCMD = 0;
    used = 0;
    for (unsigned i = 0; i < 16; i++) block[i] = 0;
    return true;
}

bool cmac_update(const uint8_t *data, size_t length)
{
    /* 总留最后一块, 到 finish 才知道要用哪一个子密钥. */
    while (length--) {
        if (used == 16) {
            if (!encrypt(block)) return false;
            used = 0;
        }
        block[used++] ^= *data++;
    }
    return true;
}

static void double_key(uint8_t k[16])
{
    unsigned carry = 0;
    for (int i = 15; i >= 0; --i) {
        unsigned t = 2u * k[i] + carry;
        k[i] = (uint8_t)t;
        carry = t >> 8;
    }
    k[15] ^= (uint8_t)(0x87u * carry);
}

bool cmac_finish(const uint8_t expected[16])
{
    uint8_t subkey[16] = {0};
    if (!encrypt(subkey)) return false;
    double_key(subkey);
    if (used != 16) {
        double_key(subkey);
        block[used] ^= 0x80;
    }
    for (unsigned i = 0; i < 16; i++) block[i] ^= subkey[i];
    if (!encrypt(block)) return false;
    uint32_t diff = 0;
    for (unsigned i = 0; i < 16; i++) diff |= block[i] ^ expected[i];
    return diff == 0;
}

void cmac_close(void)
{
    R_AES->AESMOD = 0;
    ra_module_clock('C', 31, true);
}
