#include "protocol.h"
#include "stage.h"
#include "board_config.h"
#ifndef BOOTLOADER
#include "app_memory.h"
#include "timing.h"
#include "instruments.h"
#include "pins.h"
#include "lab.h"
#include "recorder.h"
#include "wifi.h"
#include "can.h"
#include "rs485.h"
#endif
#include "ra_clock.h"
#include "ra_delay.h"
#include "ra_dtc.h"
#include <string.h>

static struct {
    unsigned owner;
    uint32_t length;
    uint32_t written;
    uint32_t previous_crc;
#ifndef BOOTLOADER
    uint32_t activity;
#endif
} session;

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t get32(const uint8_t *p)
{
    return get16(p) | ((uint32_t)get16(p + 2) << 16);
}

/* CRC-32/ISO-HDLC. 硬件一次喂 32 位, 剩下的 0 到 3 个字节单算, 不补零. */
uint32_t protocol_crc32(const uint8_t *p, size_t n)
{
    R_CRC->CRCCR0 = 4;
    R_CRC->CRCDOR = UINT32_MAX;
    while (n >= 4) {
        R_CRC->CRCDIR = get32(p);
        p += 4;
        n -= 4;
    }
    uint32_t crc = R_CRC->CRCDOR;
    while (n--) {
        crc ^= *p++;
        for (unsigned i = 0; i < 8; i++) {
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
        }
    }
    return ~crc;
}

size_t frame_size(const uint8_t *frame)
{
    unsigned n = get16(frame + 7);
    if (frame[0] != 0x5a || frame[1] != 0xa5 || frame[2] != 1 || frame[3] != 1 || frame[4] >= 128 ||
        n > BLOCK_SIZE) {
        return 0;
    }
    return FRAME_HEADER + n + 4;
}

static uint8_t receive_block(uint16_t seq, const uint8_t *data, unsigned n, uint32_t crc)
{
    uint32_t offset = (uint32_t)seq * BLOCK_SIZE;
    if (offset >= session.length) {
        return ORDER;
    }
    uint32_t remaining = session.length - offset;
    if (n != (remaining < BLOCK_SIZE ? remaining : BLOCK_SIZE)) {
        return INVALID;
    }

    /* ACK 丢了再发同一块, 不能又擦一遍扇区. */
    if (offset + n == session.written && session.previous_crc == crc) {
        return OK;
    }
    if (offset != session.written) {
        return ORDER;
    }
    if (!offset &&
        get32(data + HEADER_OFFSET + offsetof(image_header_t, length)) != session.length) {
        return INVALID;
    }
    if (!stage_write(offset, data, n)) {
        return IO_ERROR;
    }
    session.written += n;
    session.previous_crc = crc;
#ifndef BOOTLOADER
    session.activity = ra_millis();
#endif
    return OK;
}

#ifndef BOOTLOADER
static bool peripheral(unsigned cmd)
{
    return cmd == CMD_MEMORY || cmd == 0x6d || cmd == LOG_LOGIC || (cmd >= CAN_OPEN && cmd <= CAN_CONFIG) ||
           (cmd >= RS_OPEN && cmd <= RS_CANCEL) || (cmd >= TTL_OPEN && cmd <= SERIAL_LIST) ||
           (cmd >= PINS_LIST && cmd <= LAB_THERMAL) || (cmd >= LOG_START && cmd <= LAB_METER);
}

static uint8_t execute(unsigned cmd, const uint8_t *data, unsigned n, uint8_t *out, unsigned *size)
{
    if (cmd == 0x6d) {
        if (n) {
            return INVALID;
        }
        timing_resources(out);
        out[32] = can_buffer_bytes() ? 7 : 0;
        *size += 44;
        return OK;
    }
    if (cmd == CMD_MEMORY) {
        if (n && (n != 1 || data[0] != 1)) {
            return INVALID;
        }
        *size += app_memory_read(out, n != 0);
        return OK;
    }

    if (cmd == LAB_METER) {
        return meter_command(data, n, out, size);
    }
    if (cmd == LAB_PATTERN) {
        return pattern_command(data, n, out, size);
    }
    if (cmd == LAB_SPI_TARGET || cmd == LAB_IIC_TARGET) {
        if (cmd == LAB_SPI_TARGET && n && data[0] == 1 && session.owner &&
            !ra_timeout(session.activity, 10000)) {
            return BUSY;
        }
        return target_command(cmd, data, n, out, size);
    }
    if ((cmd >= LOG_START && cmd <= LOG_HISTORY) || cmd == LOG_LOGIC) {
        return recorder_command(cmd, data, n, out, size);
    }
    if (cmd >= LAB_BOARD && cmd <= LAB_THERMAL) {
        return lab_command(cmd, data, n, out, size);
    }
    if (cmd == PINS_LIST || cmd == PINS_SET) {
        return pins_command(cmd, data, n, out, size);
    }
    if (cmd >= RS_OPEN) {
        return rs485_command(cmd, data, n, out, size);
    }

    return can_command(cmd, data, n, out, size);
}

/* 2A 包头的前 8 字节是操作编号, 后面是原命令和参数.
 * 串口偶尔多出一个字节, 重试时回放最近一次应答, 避免重复发送和漏读.
 * 同号却换了参数就拒绝, 否则主机会把旧应答当成新操作的结果. */
static uint8_t transaction(const uint8_t *data, unsigned n, uint8_t *out, unsigned *size)
{
    static struct {
        uint8_t token[8];
        uint8_t payload[REPLY_MAX - FRAME_HEADER - 5];
        uint8_t status;
        unsigned length;
        uint32_t crc;
        bool valid;
    } last;

    if (n < 9 || !peripheral(data[8])) {
        return INVALID;
    }
    uint32_t crc = protocol_crc32(data + 8, n - 8);
    if (!last.valid || memcmp(last.token, data, sizeof(last.token))) {
        last.length = 0;
        last.status = execute(data[8], data + 9, n - 9, last.payload, &last.length);
        memcpy(last.token, data, sizeof(last.token));
        last.crc = crc;
        last.valid = true;
    } else if (last.crc != crc) {
        return ORDER;
    }
    memcpy(out, last.payload, last.length);
    *size += last.length;
    return last.status;
}
#endif

static uint8_t process(unsigned link, const uint8_t *frame, uint32_t crc, reply_t *reply)
{
    unsigned cmd = frame[4];
    unsigned n = get16(frame + 7);
    const uint8_t *data = frame + FRAME_HEADER;
    uint8_t *out = reply->bytes + FRAME_HEADER + 1;
#ifndef BOOTLOADER
    if (cmd == 0x6c) {
        return trace_page(data, n, &reply->wire, &reply->size);
    }
#endif
    if (cmd == CMD_INFO && n == 0) {
#ifdef BOOTLOADER
        out[0] = 0;
#else
        out[0] = 1;
#endif
        out[1] = firmware_result();
        memcpy(out + 2, &APP_HEADER->version, 4);
        memcpy(out + 6, &APP_HEADER->length, 4);
        memcpy(out + 10, APP_HEADER->tag, 16);
        reply->size += 26;
        return OK;
    }

    /* 复位, 救援和配网仍然只接受有线命令, 远端不能断开自己的连接. */
    if (link == LINK_SERIAL && !n) {
        if (cmd == CMD_ENTER || cmd == CMD_RUN) {
#ifndef BOOTLOADER
            recorder_stop();
#endif
            reply->reset = cmd == CMD_ENTER ? BOOT_RESCUE : BOOT_NORMAL;
            return OK;
        }
#ifndef BOOTLOADER
        if (cmd == CMD_WIFI || cmd == CMD_WIFI_OFF) {
            return wifi_listen(cmd == CMD_WIFI) ? OK : IO_ERROR;
        }
        if (cmd == CMD_ESP_INFO) {
            wifi_info_t info;
            if (!wifi_status(&info)) {
                return IO_ERROR;
            }
            memcpy(out, &info, sizeof(info));
            reply->size += sizeof(info);
            return OK;
        }
#endif
    }
#ifndef BOOTLOADER
    /* UART 和 TCP 都在 APP 主任务里分派. 共用一份外设状态和实时队列.
     * 只放行明确支持的外设命令, ESP 存储和配网不经过这个入口. */
    if (cmd == CMD_TRANSACTION || peripheral(cmd)) {
        if (cmd == CMD_TRANSACTION) {
            return transaction(data, n, out, &reply->size);
        }
        return execute(cmd, data, n, out, &reply->size);
    }
    /* 配置只走控制串口. 重连可能阻塞主任务, 记录中不切网络. */
    if (link == LINK_SERIAL && n && (cmd == CMD_WIFI_JOIN || cmd == CMD_WIFI_IPV4) && recorder_bytes()) {
        return BUSY;
    }
    if (link == LINK_SERIAL && cmd == CMD_WIFI_IPV4) {
        if (!n) {
            wifi_ipv4_t info;
            if (!wifi_ipv4(&info)) {
                return IO_ERROR;
            }
            memcpy(out, &info, sizeof(info));
            reply->size += sizeof(info);
            return OK;
        }
        if ((n != 1 || data[0] != 1) && (n != 13 || data[0])) {
            return INVALID;
        }
        return wifi_address(data, n) ? OK : IO_ERROR;
    }
    if (link == LINK_SERIAL && cmd == CMD_WIFI_JOIN) {
        return wifi_join(data, n) ? OK : IO_ERROR;
    }
    if (link == LINK_SERIAL && n >= 4) {
        uint32_t offset = get32(data);
        if (cmd == CMD_ESP_READ && n == 6) {
            unsigned count = get16(data + 4);
            if (!wifi_storage(LWESP_SYSFLASH_READ, offset, out, count)) {
                return IO_ERROR;
            }
            reply->size += count;
            return OK;
        }
        if (cmd == CMD_ESP_WRITE && n > 4 && n <= ESP_PAGE + 4) {
            memcpy(out, data + 4, n - 4);
            return wifi_storage(LWESP_SYSFLASH_WRITE, offset, out, n - 4) ? OK : IO_ERROR;
        }
        if (cmd == CMD_ESP_ERASE && n == 4) {
            return wifi_storage(LWESP_SYSFLASH_ERASE, offset, NULL, ESP_SECTOR) ? OK : IO_ERROR;
        }
    }
#endif
#ifndef BOOTLOADER
    if (cmd >= CMD_BEGIN && cmd <= CMD_INSTALL && spi_target_active()) {
        return BUSY;
    }
#endif
    if (cmd == CMD_BEGIN && n == 4) {
        uint32_t length = get32(data);
        if (length <= 256 || length > APP_CAPACITY || length % 4) {
            return INVALID;
        }
#ifndef BOOTLOADER
        /* 有线传到一半拔掉, 允许下一次无线升级接手. */
        if (link == LINK_WIFI && session.owner == LINK_SERIAL &&
            !ra_timeout(session.activity, 10000)) {
            return BUSY;
        }
        session.activity = ra_millis();
#endif
        session.owner = link;
        session.written = 0;
        session.length = length;
        return OK;
    }
    if (session.owner != link) {
        return ORDER;
    }
    if (cmd == CMD_DATA) {
        return receive_block(get16(frame + 5), data, n, crc);
    }
    if (cmd == CMD_INSTALL && n == 0) {
        if (session.written != session.length) {
            return ORDER;
        }
#ifndef BOOTLOADER
        recorder_stop();
#endif
        reply->reset = BOOT_INSTALL;
        return OK;
    }
    return INVALID;
}

void protocol_dispatch(unsigned link, const uint8_t *frame, size_t length, reply_t *reply)
{
    reply->size = 0;
    reply->wire = reply->bytes;
    reply->reset = NO_RESET;
    if (length < FRAME_HEADER || length != frame_size(frame)) {
        return;
    }
    uint32_t crc = get32(frame + length - 4);
    reply->size = 1;
    uint8_t status =
        crc == protocol_crc32(frame, length - 4) ? process(link, frame, crc, reply) : BAD_CRC;
    uint8_t *out = reply->wire;
    memcpy(out, frame, FRAME_HEADER);
    out[4] |= 0x80;
    out[FRAME_HEADER] = status;
    out[7] = reply->size;
    out[8] = reply->size >> 8;
    reply->size += FRAME_HEADER;
    crc = protocol_crc32(out, reply->size);
    memcpy(out + reply->size, &crc, 4);
    reply->size += 4;
}

/* 一问一答. DTC 一次最多收一帧, 回 ACK 前就把下一帧挂好. */
static ra_sci_t uart;
static ra_dtc_info_t rx;
static uint8_t frame[FRAME_MAX];
static unsigned last_count;
static uint32_t last_time;

static bool arm_rx(void)
{
    ra_dtc_xfer_t x = {
        .mode = RA_DTC_MODE_NORMAL,
        .size = RA_DTC_SIZE_BYTE,
        .src = (const void *)&uart.regs->RDR,
        .dst = frame,
        .dst_addr = RA_DTC_ADDR_INC,
        .count = FRAME_MAX,
    };
    last_count = 0;
    uart.regs->SCR_b.RIE = 0;
    ra_dtc_disable(uart.irq_rxi);
    ra_sci_rx_clear(&uart);
    bool ok =
        ra_dtc_setup(uart.irq_rxi, &rx, &x, 1) == RA_OK && ra_dtc_enable(uart.irq_rxi) == RA_OK;
    uart.regs->SCR_b.RIE = 1;
    return ok;
}

bool protocol_init(void)
{
    const ra_pin_cfg_t tx = {
        .pin = BOARD_CONSOLE_TX_PIN,
        .psel = RA_PSEL_SCI_C,
        .dir_out = true,
        .level = true,
    };
    const ra_pin_cfg_t rx_pin = {
        .pin = BOARD_CONSOLE_RX_PIN,
        .psel = RA_PSEL_SCI_C,
    };
    if (ra_pin_cfg(&tx) != RA_OK || ra_pin_cfg(&rx_pin) != RA_OK ||
        ra_sci_init(&uart, BOARD_CONSOLE_SCI_CH, BOARD_CONSOLE_BAUD, true) != RA_OK) {
        return false;
    }
    ra_module_clock('C', 1, false);
    return ra_dtc_init() == RA_OK && arm_rx();
}

void protocol_poll(void)
{
    unsigned count = FRAME_MAX - ra_dtc_remaining(&rx);
    if (!count) {
        return;
    }
    __DMB();
    uint32_t now = ra_millis();
    if (count != last_count) {
        last_count = count;
        last_time = now;
    }

    size_t start = 0;
    size_t n = 0;
    while (count - start >= FRAME_HEADER) {
        n = frame_size(frame + start);
        if (n) {
            break;
        }
        ++start;
    }
    if (!n || count - start < n) {
        if ((count == FRAME_MAX || now - last_time > 100) && !arm_rx()) {
            firmware_reset(BOOT_RESCUE);
        }
        return;
    }
    ra_dtc_disable(uart.irq_rxi);
    reply_t reply;
    protocol_dispatch(LINK_SERIAL, frame + start, n, &reply);
#ifndef BOOTLOADER
    if (frame[start + 4] == CMD_WIFI_JOIN) {
        memset(frame, 0, count);
    }
#endif
    if (!arm_rx()) {
        firmware_reset(BOOT_RESCUE);
    }
    ra_sci_write(&uart, reply.wire, reply.size, 0);
    if (reply.reset != NO_RESET) {
        ra_sci_flush(&uart, 0);
        firmware_reset(reply.reset);
    }
}
