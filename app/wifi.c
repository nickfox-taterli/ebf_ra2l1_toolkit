#include "wifi.h"
#include "lwesp/lwesp_dhcp.h"
#include "protocol.h"
#include "ra_delay.h"
#include <string.h>

#define SERVER_PORT 8266
#define DISCOVERY_PORT 8267
#define IDLE_MS 120000u

static bool started;
static bool auto_listen;
static bool listening;
static uint32_t capacity;
static uint32_t last_activity;
static lwesp_conn_p peer;
static uint8_t packet[FRAME_MAX];
static size_t received;
static bool pending;

/* ESP 有两个连接名额. 一个接上位机的 TCP 命令, 另一个只处理局域网发现.
 * 广播只认固定问句, 不执行总线命令, 也不返回热点名等配网信息. */
static lwesp_conn_p discovery;
static bool requested;
static bool discoverable;
static uint32_t next_probe;

static lwespr_t on_discovery(lwesp_evt_t *event)
{
    switch (lwesp_evt_get_type(event)) {
    case LWESP_EVT_CONN_RECV: {
        static const char query[] = "RA2L1 FIND 1";
        char bytes[sizeof(query) - 1];
        lwesp_conn_p conn = lwesp_conn_get_from_evt(event);
        lwesp_pbuf_p data = lwesp_evt_conn_recv_get_buff(event);

        if (lwesp_pbuf_length(data, 1) == sizeof(bytes) &&
            lwesp_pbuf_copy(data, bytes, sizeof(bytes), 0) == sizeof(bytes) &&
            !memcmp(bytes, query, sizeof(bytes))) {
            requested = true;
        }
        lwesp_conn_recved(conn, data);
        break;
    }

    case LWESP_EVT_CONN_CLOSE:
        discovery = NULL;
        requested = false;
        break;

    default:
        break;
    }

    return lwespOK;
}

static void discover(void)
{
    if (!discoverable || !lwesp_sta_has_ip()) {
        return;
    }

    lwesp_core_lock();
    lwesp_conn_p conn = discovery;
    bool reply = requested;
    requested = false;
    lwesp_core_unlock();

    if (!conn) {
        /* UDP 模式 2 会跟随最后一个发包方, 应答单播回发起发现的电脑.
         * 模组刚掉线时隔几秒再试, 避免影响串口控制. */
        if ((int32_t)(ra_millis() - next_probe) < 0) {
            return;
        }
        next_probe = ra_millis() + 5000;

        lwesp_conn_start_t start = {
            .type = LWESP_CONN_TYPE_UDP,
            .remote_host = "255.255.255.255",
            .remote_port = DISCOVERY_PORT,
            .ext.udp.local_port = DISCOVERY_PORT,
            .ext.udp.mode = 2,
        };
        lwesp_conn_startex(&discovery, &start, NULL, on_discovery, 1);
        return;
    }

    /* 空闲超时只收起 TCP. 再次发现时可唤醒监听, 不需要接回串口. */
    if (reply && wifi_listen(true)) {
        static const char answer[] = "RA2L1 APP 1 8266";
        lwesp_conn_send(conn, answer, sizeof(answer) - 1, NULL, 1);
    }
}

/* 回调在 lwESP 的处理线程里跑. 只拼帧, 擦写 Flash 和阻塞发送都留给 APP 任务. */
static lwespr_t on_connection(lwesp_evt_t *event)
{
    lwesp_conn_p conn = lwesp_conn_get_from_evt(event);
    switch (lwesp_evt_get_type(event)) {
    case LWESP_EVT_CONN_ACTIVE:
        if (peer || pending) {
            lwesp_conn_close(conn, 0);
            break;
        }
        peer = conn;
        received = 0;
        break;

    case LWESP_EVT_CONN_CLOSE:
        if (conn == peer) {
            peer = NULL;
        }
        break;

    case LWESP_EVT_CONN_RECV: {
        lwesp_pbuf_p buf = lwesp_evt_conn_recv_get_buff(event);
        size_t n = lwesp_pbuf_length(buf, 1);
        lwesp_conn_recved(conn, buf);
        if (conn != peer || pending || n > sizeof(packet) - received) {
            lwesp_conn_close(conn, 0);
            break;
        }
        /* TCP 一次回调可能只有半个帧头. 凑齐头再看长度, 收满才交给主任务.
         * 主机必须等应答, 因此这里多出的字节不能当作下一条命令. */
        received += lwesp_pbuf_copy(buf, packet + received, n, 0);
        if (received >= FRAME_HEADER) {
            size_t total = frame_size(packet);
            if (!total || received > total) {
                lwesp_conn_close(conn, 0);
            } else {
                pending = received == total;
            }
        }
        break;
    }

    default:
        break;
    }
    return lwespOK;
}

void wifi_init(void)
{
    /* 异步复位模组. 没装 ESP 或连不上 AP 时, 有线升级也能照常用. */
    started = lwesp_init(NULL, 0) == lwespOK;
    auto_listen = started;
}

static bool set_server(bool on)
{
    auto_listen = false;
    if (!started) {
        return false;
    }
    if (listening != on) {
        if (lwesp_set_server(on, SERVER_PORT, 1, IDLE_MS / 1000, on_connection, NULL, NULL, 1) !=
            lwespOK) {
            return false;
        }
        listening = on;
        if (!on) {
            /* 关监听后, 模组仍可能保留已建立的连接. */
            lwesp_core_lock();
            lwesp_conn_p conn = peer;
            peer = NULL;
            pending = false;
            lwesp_core_unlock();
            if (conn) {
                lwesp_conn_close(conn, 1);
            }
        }
    }
    last_activity = ra_millis();
    return true;
}

bool wifi_listen(bool on)
{
    if (!set_server(on)) {
        return false;
    }

    /* 显式关 WiFi 监听时一起关发现, 防止广播又把 TCP 唤醒. */
    discoverable = on;
    if (!on) {
        lwesp_core_lock();
        lwesp_conn_p conn = discovery;
        requested = false;
        lwesp_core_unlock();

        if (conn) {
            lwesp_conn_close(conn, 1);
        }
    }
    return true;
}

static uint32_t user_size(void)
{
    if (!capacity &&
        lwesp_sysflash(LWESP_SYSFLASH_QUERY, 0, &capacity, sizeof(capacity)) != lwespOK) {
        capacity = 0;
    }
    return capacity;
}

bool wifi_join(const uint8_t *params, size_t length)
{
    /* 串口配网一次. ESP-AT 默认 SYSSTORE=1, 让模组自己的 NVS 记住热点. */
    if (!started || length < 2 || params[0] == 0 || params[0] > 32 || params[0] >= length ||
        length - 1 - params[0] > 64) {
        return false;
    }
    for (size_t i = 1; i < length; ++i) {
        if (!params[i] || params[i] == '\r' || params[i] == '\n') {
            return false;
        }
    }
    if (!wifi_listen(false)) {
        return false;
    }
    auto_listen = true;
    char ssid[33] = {0};
    char password[65] = {0};
    memcpy(ssid, params + 1, params[0]);
    memcpy(password, params + 1 + params[0], length - 1 - params[0]);
    lwespr_t res = lwesp_sta_join(ssid, password, NULL, NULL, NULL, 1);
    for (volatile char *p = password; p != password + sizeof(password); ++p) {
        *p = 0;
    }
    if (res != lwespOK || lwesp_sta_autojoin(1, NULL, NULL, 1) != lwespOK) {
        return false;
    }
    return true;
}

bool wifi_status(wifi_info_t *out)
{
    if (!started) {
        return false;
    }
    lwesp_ip_t ip = {0};
    if (lwesp_sta_getip(&ip, NULL, NULL, NULL, NULL, 1) != lwespOK) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    memcpy(out->ip, ip.addr.ip4.addr, sizeof(out->ip));
    out->state = out->ip[0] ? 2 : lwesp_sta_is_joined();
    out->listening = listening;
    uint32_t size = user_size();
    memcpy(out->capacity, &size, sizeof(size));
    lwesp_sta_info_ap_t ap = {0};
    if (out->state && lwesp_sta_get_ap_info(&ap, NULL, NULL, 1) == lwespOK) {
        memcpy(out->ssid, ap.ssid, sizeof(out->ssid));
    }
    return true;
}

/* 保留 08 的旧布局. 0F 单独查地址参数和无线质量, 不回传密码. */
bool wifi_ipv4(wifi_ipv4_t *out)
{
    lwesp_ip_t ip = {0}, gateway = {0}, mask = {0};
    lwesp_mac_t mac = {0};
    if (!started || lwesp_sta_getip(&ip, &gateway, &mask, NULL, NULL, 1) != lwespOK ||
        lwesp_sta_getmac(&mac, NULL, NULL, 1) != lwespOK) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->dhcp = 255;
    lwesp_sta_copy_ip(NULL, NULL, NULL, &out->dhcp);
    out->listening = listening;
    memcpy(out->ip, ip.addr.ip4.addr, 4);
    memcpy(out->gateway, gateway.addr.ip4.addr, 4);
    memcpy(out->mask, mask.addr.ip4.addr, 4);
    memcpy(out->mac, mac.mac, 6);
    lwesp_sta_info_ap_t ap = {0};
    if (lwesp_sta_get_ap_info(&ap, NULL, NULL, 1) == lwespOK && ap.ssid[0]) {
        out->connected = 1;
        out->channel = ap.ch;
        memcpy(out->rssi, &ap.rssi, 2);
        memcpy(out->ssid, ap.ssid, 32);
    }
    return true;
}

bool wifi_address(const uint8_t *params, unsigned n)
{
    if (!started || !wifi_listen(false)) {
        return false;
    }
    auto_listen = true;
    lwespr_t res;
    if (n == 1) {
        res = lwesp_dhcp_set_config(1, 0, 1, NULL, NULL, 1);
    } else {
        /* CIPSTA 和 DHCP 二选一. 直接设站点三元组, 不先禁 DHCP,
         * 这样参数遭拒时不会因为前一条命令把自己留在无地址状态. */
        lwesp_ip_t ip = {0}, gateway = {0}, mask = {0};
        memcpy(ip.addr.ip4.addr, params + 1, 4);
        memcpy(gateway.addr.ip4.addr, params + 5, 4);
        memcpy(mask.addr.ip4.addr, params + 9, 4);
        res = lwesp_sta_setip(&ip, &gateway, &mask, NULL, NULL, 1);
    }
    /* 只重启 ESP, 让旧租约和套接字失效. APP 仍从原有 SCI1 应答. */
    return res == lwespOK && lwesp_reset(NULL, NULL, 1) == lwespOK;
}

bool wifi_storage(lwesp_sysflash_op_t op, uint32_t offset, uint8_t *data, unsigned n)
{
    if (!started || !n || (op != LWESP_SYSFLASH_ERASE && n > ESP_PAGE) || offset >= user_size() ||
        n > capacity - offset) {
        return false;
    }
    return lwesp_sysflash(op, offset, data, n) == lwespOK;
}

void wifi_poll(void)
{
    if (auto_listen && lwesp_sta_has_ip()) {
        wifi_listen(true);
    }
    discover();
    if (!listening) {
        return;
    }
    lwesp_core_lock();
    lwesp_conn_p conn = peer;
    size_t n = pending ? received : 0;
    if (!conn) {
        pending = false;
    }
    lwesp_core_unlock();
    if (conn && n) {
        reply_t reply;
        protocol_dispatch(LINK_WIFI, packet, n, &reply);
        /* 应答用自己的缓冲区. 下一帧可能在 SEND OK 之前到,
         * 这里先让出接收区, 再阻塞等模组发完. */
        lwesp_core_lock();
        received = 0;
        pending = false;
        bool active = peer == conn;
        lwesp_core_unlock();
        last_activity = ra_millis();
        if (active && reply.size &&
            lwesp_conn_send(conn, reply.wire, reply.size, NULL, 1) == lwespOK &&
            reply.reset == BOOT_INSTALL) {
            wifi_listen(false);
            firmware_reset(BOOT_INSTALL);
        }
    }
    if (ra_timeout(last_activity, IDLE_MS)) {
        set_server(false);
    }
}
