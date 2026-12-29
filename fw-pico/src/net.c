// SPDX-License-Identifier: Apache-2.0
// Wi-Fi station (cyw43, poll mode) and the TCP line socket. Received bytes are queued in the lwIP callback and
// handled from the main loop, so GPIB transfers never run inside lwIP.
#include "net.h"

#include <stdio.h>
#include <string.h>

#include "hardware/flash.h"
#include "ble.h"
#include "id.h"
#include "craft.h"
#include "line.h"
#include "web.h"
#include "lwip/apps/mdns.h"
#include "lwip/tcp.h"
#include "lwip/udp.h"
#include "mbedtls/aes.h"
#include "mbedtls/sha256.h"
#include "pico/btstack_flash_bank.h"
#include "pico/cyw43_arch.h"
#include "pico/flash.h"
#include "pico/rand.h"
#include "pico/stdlib.h"
#include "pico/unique_id.h"

// Mains/USB powered: radio always awake for low latency. Battery builds turn power saving on (-DCRAFT_WIFI_POWERSAVE=ON).
#if CRAFT_WIFI_POWERSAVE
#define WIFI_PM CYW43_PERFORMANCE_PM
#else
#define WIFI_PM CYW43_NONE_PM
#endif
// Wi-Fi settings in flash, encrypted with AES-128-CTR. The key is derived from the board's unique id, so a flash dump
// shows no readable name or password and the copy does not decrypt on another board. The RP2040 has no secure key
// storage, so someone holding the board can still recover them; the RP2350 (OTP key, secure boot) closes that gap.
#define CONFIG_MAGIC_PLAIN  0x42435731u   // "BCW1": first version, stored in the clear (migrated on start)
#define CONFIG_MAGIC_SEALED 0x42435732u   // "BCW2"
#define SECRET_CHECK 0x0b05c0deu
// The sector just below BTstack's bonding data. On the RP2040 that data is in the last two sectors, so this is the
// third from the end; on the RP2350 the SDK keeps the very last sector free and everything sits one sector lower.
#define CONFIG_OFFSET (PICO_FLASH_BANK_STORAGE_OFFSET - FLASH_SECTOR_SIZE)
// The first firmware version kept the settings in the clear in the very last sector.
#define LEGACY_OFFSET (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE)

typedef struct {
    char ssid[33];
    char pass[64];
    uint32_t check;
} config_t;

typedef struct {
    uint32_t magic;
    uint8_t nonce[16];
    uint8_t sealed[sizeof(config_t)];
} stored_t;

static config_t cfg;
static bool radio_up, connecting;
static int last_link = CYW43_LINK_DOWN;
static uint32_t retry_at;
static struct tcp_pcb *listener, *client;

// Bytes from the client, filled in the lwIP receive callback and drained by net_poll().
static uint8_t rx[1024];
static volatile size_t rx_head, rx_tail;
static craft_input_t tcp_in;

static void crypt(const uint8_t nonce[16], const void *in, void *out, size_t n) {
    // The label carries the device name, so that one device's stored settings mean nothing to another firmware
    char label[40];
    snprintf(label, sizeof label, "%s wifi v1", craft_device()->name);
    pico_unique_board_id_t id;
    pico_get_unique_board_id(&id);
    uint8_t material[PICO_UNIQUE_BOARD_ID_SIZE_BYTES + sizeof label], digest[32], counter[16], block[16];
    size_t used = strlen(label) + 1;        // with its terminating zero, as the first firmware hashed it
    memcpy(material, id.id, PICO_UNIQUE_BOARD_ID_SIZE_BYTES);
    memcpy(material + PICO_UNIQUE_BOARD_ID_SIZE_BYTES, label, used);
    mbedtls_sha256(material, PICO_UNIQUE_BOARD_ID_SIZE_BYTES + used, digest, 0);
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    mbedtls_aes_setkey_enc(&aes, digest, 128);
    memcpy(counter, nonce, 16);
    size_t off = 0;
    mbedtls_aes_crypt_ctr(&aes, n, &off, counter, block, in, out);
    mbedtls_aes_free(&aes);
    memset(digest, 0, sizeof digest);
}

static void write_config(void *param) {
    static uint8_t page[FLASH_PAGE_SIZE];
    memset(page, 0xff, sizeof page);
    memcpy(page, param, sizeof(stored_t));
    flash_range_erase(CONFIG_OFFSET, FLASH_SECTOR_SIZE);
    flash_range_program(CONFIG_OFFSET, page, sizeof page);
}

static void erase_legacy(void *param) { flash_range_erase(LEGACY_OFFSET, FLASH_SECTOR_SIZE); }

static bool save_config(const config_t *c) {
    stored_t s = { .magic = CONFIG_MAGIC_SEALED };
    rng_128_t r;
    get_rand_128(&r);
    memcpy(s.nonce, &r, sizeof s.nonce);
    config_t plain = *c;
    plain.check = SECRET_CHECK;
    crypt(s.nonce, &plain, s.sealed, sizeof plain);
    memset(&plain, 0, sizeof plain);
    return flash_safe_execute(write_config, &s, 1000) == PICO_OK;
}

static void load_config(void) {
    const uint8_t *flash = (const uint8_t *)(XIP_BASE + CONFIG_OFFSET);
    uint32_t magic;
    memcpy(&magic, flash, sizeof magic);
    memset(&cfg, 0, sizeof cfg);
    if (magic == CONFIG_MAGIC_SEALED) {
        stored_t s;
        memcpy(&s, flash, sizeof s);
        crypt(s.nonce, s.sealed, &cfg, sizeof cfg);
        if (cfg.check != SECRET_CHECK) memset(&cfg, 0, sizeof cfg);   // another board's flash image
    }
    // First firmware version: { magic, ssid[33], pass[64] } in the clear in the last sector. Take it over if nothing
    // newer is stored, then erase it. The magic check keeps BTstack's own data in that sector untouched.
    const uint8_t *legacy = (const uint8_t *)(XIP_BASE + LEGACY_OFFSET);
    memcpy(&magic, legacy, sizeof magic);
    if (magic == CONFIG_MAGIC_PLAIN) {
        if (!cfg.ssid[0]) {
            memcpy(cfg.ssid, legacy + 4, sizeof cfg.ssid);
            memcpy(cfg.pass, legacy + 4 + sizeof cfg.ssid, sizeof cfg.pass);
            cfg.ssid[sizeof cfg.ssid - 1] = 0;
            cfg.pass[sizeof cfg.pass - 1] = 0;
            save_config(&cfg);
        }
        flash_safe_execute(erase_legacy, NULL, 1000);
    }
    cfg.ssid[sizeof cfg.ssid - 1] = 0;
    cfg.pass[sizeof cfg.pass - 1] = 0;
}

// ---- TCP socket ----

static bool tcp_unsent;                     // queued with tcp_write, pushed out by net_poll

static void tcp_sink(const void *data, size_t n) {
    const uint8_t *p = data;
    absolute_time_t deadline = make_timeout_time_ms(2000);
    while (n && client) {
        size_t room = tcp_sndbuf(client);
        size_t k = n < room ? n : room;
        err_t err = k ? tcp_write(client, p, (u16_t)k, TCP_WRITE_FLAG_COPY) : ERR_MEM;
        if (err == ERR_MEM) {               // send what is queued and wait for acknowledgements to free memory
            if (time_reached(deadline)) return;
            tcp_output(client);
            cyw43_arch_poll();
            continue;
        }
        if (err != ERR_OK) return;
        p += k;
        n -= k;
        tcp_unsent = true;                  // no tcp_output here: the pieces of one reply share a segment
    }
}

static void drop_client(void) {
    if (!client) return;
    tcp_arg(client, NULL);
    tcp_recv(client, NULL);
    tcp_err(client, NULL);
    if (tcp_close(client) != ERR_OK) tcp_abort(client);
    client = NULL;
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    if (!p) {                               // remote closed
        drop_client();
        return ERR_OK;
    }
    for (struct pbuf *q = p; q; q = q->next) {
        const uint8_t *d = q->payload;
        for (u16_t i = 0; i < q->len; i++) {
            size_t next = (rx_head + 1) % sizeof rx;
            if (next == rx_tail) break;     // full: drop the rest, the host is far ahead of the bus
            rx[rx_head] = d[i];
            rx_head = next;
        }
    }
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    return ERR_OK;
}

static void on_err(void *arg, err_t err) { client = NULL; }

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err) {
    if (err != ERR_OK || !pcb) return ERR_VAL;
    drop_client();                          // one client at a time; the newest wins
    client = pcb;
    rx_head = rx_tail = 0;
    tcp_in.len = 0;
    tcp_in.escape = false;
    tcp_nagle_disable(pcb);
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_err);
    return ERR_OK;
}

static void start_server(void) {
    if (listener) return;
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
    if (!pcb || tcp_bind(pcb, IP_ANY_TYPE, NET_PORT) != ERR_OK) return;
    listener = tcp_listen_with_backlog(pcb, 1);
    tcp_accept(listener, on_accept);
}

// ---- Discovery ----
// A UDP datagram "++id" to port 5025, usually sent to the broadcast address, is answered with the ++id line. A client
// finds every adapter on the network with one packet and no mDNS library.

static void finder_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port) {
    char q[4], line[ID_LINE_MAX];
    bool ask = p->tot_len >= sizeof q && p->tot_len <= 8 && pbuf_copy_partial(p, q, sizeof q, 0) == sizeof q && memcmp(q, "++id", 4) == 0;
    pbuf_free(p);
    if (!ask) return;
    int n = id_line(line, sizeof line);
    struct pbuf *r = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM);
    if (!r) return;
    memcpy(r->payload, line, (size_t)n);
    udp_sendto(pcb, r, addr, port);
    pbuf_free(r);
}

static void start_finder(void) {
    struct udp_pcb *pcb = udp_new_ip_type(IPADDR_TYPE_ANY);
    if (!pcb) return;
    if (udp_bind(pcb, IP_ANY_TYPE, NET_PORT) != ERR_OK) { udp_remove(pcb); return; }
    udp_recv(pcb, finder_recv, NULL);
}

// ---- Wi-Fi ----

static bool radio_init(void) {
    if (radio_up) return true;
    if (cyw43_arch_init()) return false;
    ble_init();
    radio_up = true;
    return true;
}

static void connect(void) {
    static bool sta_up;
    if (!cfg.ssid[0] || !radio_init()) return;
    if (!sta_up) {      // the station netif exists only after STA mode is enabled
        cyw43_arch_enable_sta_mode();
        netif_set_hostname(netif_default, id_name());
        mdns_resp_init();
        mdns_resp_add_netif(netif_default, id_name());
        if (craft_device()->service) mdns_resp_add_service(netif_default, id_name(), craft_device()->service, DNSSD_PROTO_TCP, NET_PORT, NULL, NULL);
        start_finder();
        sta_up = true;
    }
    cyw43_arch_wifi_connect_async(cfg.ssid, cfg.pass[0] ? cfg.pass : NULL,
                                  cfg.pass[0] ? CYW43_AUTH_WPA2_AES_PSK : CYW43_AUTH_OPEN);
    connecting = true;
}

void net_init(void) {
    tcp_in.sink = tcp_sink;
    load_config();
    radio_init();       // BLE is always on; Wi-Fi joins only when a network is stored
    connect();
}

void net_poll(void) {
    if (!radio_up) return;
    cyw43_arch_poll();
    int link = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
    if (link != last_link) {
        last_link = link;
        if (link == CYW43_LINK_UP) {
            cyw43_wifi_pm(&cyw43_state, WIFI_PM);
            start_server();
            web_start();
            mdns_resp_announce(netif_default);
        }
    }
    if (connecting && (link == CYW43_LINK_FAIL || link == CYW43_LINK_NONET || link == CYW43_LINK_BADAUTH)) {
        connecting = false;
        retry_at = to_ms_since_boot(get_absolute_time()) + 10000;
    }
    if (!connecting && link != CYW43_LINK_UP && cfg.ssid[0] &&
        (int32_t)(to_ms_since_boot(get_absolute_time()) - retry_at) >= 0) {
        connect();
    }
    while (rx_tail != rx_head) {
        uint8_t c = rx[rx_tail];
        rx_tail = (rx_tail + 1) % sizeof rx;
        craft_feed(&tcp_in, c);
    }
    if (tcp_unsent) {
        tcp_unsent = false;
        if (client) tcp_output(client);
    }
    web_poll();
    ble_poll();
}

bool net_set_wifi(const char *ssid, const char *pass) {
    config_t n = {0};
    strncpy(n.ssid, ssid, sizeof n.ssid - 1);
    strncpy(n.pass, pass, sizeof n.pass - 1);
    if (!save_config(&n)) return false;
    cfg = n;
    memset(&n, 0, sizeof n);
    if (radio_up) {
        drop_client();
        cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
        last_link = CYW43_LINK_DOWN;
    }
    connecting = false;
    connect();
    return true;
}

static bool led;

void net_led(bool on) {
    led = on;
    if (radio_up) cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

bool net_led_state(void) { return led; }

void net_status(char *buf, size_t n) {
    if (!cfg.ssid[0]) { snprintf(buf, n, "wifi off\n"); return; }
    int link = radio_up ? cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) : CYW43_LINK_DOWN;
    const char *s = link == CYW43_LINK_UP ? "up" : link == CYW43_LINK_JOIN ? "joining" : link == CYW43_LINK_NOIP ? "no address yet"
                  : link == CYW43_LINK_BADAUTH ? "wrong password" : link == CYW43_LINK_NONET ? "network not found"
                  : link == CYW43_LINK_FAIL ? "failed" : "down";
    if (link == CYW43_LINK_UP)
        snprintf(buf, n, "wifi %s: up, %s port %d (%s.local), console http://%s.local/%s\n", cfg.ssid,
                 ip4addr_ntoa(netif_ip4_addr(netif_default)), NET_PORT, id_name(), id_name(), client ? ", client connected" : "");
    else
        snprintf(buf, n, "wifi %s: %s\n", cfg.ssid, s);
}
