// SPDX-License-Identifier: Apache-2.0
// Wi-Fi as a station, the line protocol on a TCP socket (port 5025, one client, the newest wins), and the answer to a
// UDP "++id" on the same port. The sockets do not wait: the main task looks at them in net_poll().
#include "radio.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>

#include "craft.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "id.h"
#include "line.h"
#include "lwip/sockets.h"
#include "mbedtls/aes.h"
#include "mbedtls/sha256.h"
#include "nvs.h"
#include "nvs_flash.h"

// The network's name and password, encrypted with a key made from the chip's MAC address: a copy of the flash shows
// neither, nor works in another board. Who holds the board can still get at them; ESP-IDF's flash encryption closes that.
#define SECRET_CHECK 0x0b05c0deu
typedef struct { char ssid[33], pass[65]; uint32_t check; } config_t;
typedef struct { uint8_t nonce[16], sealed[sizeof(config_t)]; } stored_t;

static config_t cfg;
static esp_netif_t *netif;
static bool started;
static volatile bool up, joining;
static volatile uint8_t why;                            // the reason of the last failure
static volatile uint32_t retry_at;
static int server = -1, finder = -1, client = -1;
static craft_input_t in;

static void seal(const uint8_t nonce[16], const void *from, void *to, size_t n) {
    uint8_t material[6 + 40] = { 0 }, digest[32], counter[16], block[16];
    size_t off = 0;
    esp_efuse_mac_get_default(material);
    int used = snprintf((char *)material + 6, 40, "%.20s wifi v1", craft_device()->name);
    mbedtls_sha256(material, 6 + (size_t)used, digest, 0);
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    mbedtls_aes_setkey_enc(&aes, digest, 128);
    memcpy(counter, nonce, 16);
    mbedtls_aes_crypt_ctr(&aes, n, &off, counter, block, from, to);
    mbedtls_aes_free(&aes);
    memset(digest, 0, sizeof digest);
}

static bool save_config(const config_t *c) {
    stored_t s;
    config_t plain = *c;
    nvs_handle_t h;
    plain.check = SECRET_CHECK;
    esp_fill_random(s.nonce, sizeof s.nonce);
    seal(s.nonce, &plain, s.sealed, sizeof plain);
    memset(&plain, 0, sizeof plain);
    if (nvs_open("craft", NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t e = c->ssid[0] ? nvs_set_blob(h, "wifi", &s, sizeof s) : nvs_erase_key(h, "wifi");
    if (e == ESP_ERR_NVS_NOT_FOUND) e = ESP_OK;         // nothing to forget
    bool ok = e == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

static void load_config(void) {
    stored_t s;
    size_t n = sizeof s;
    nvs_handle_t h;
    if (nvs_open("craft", NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, "wifi", &s, &n) == ESP_OK && n == sizeof s) {
        seal(s.nonce, s.sealed, &cfg, sizeof cfg);
        if (cfg.check != SECRET_CHECK) memset(&cfg, 0, sizeof cfg);
    }
    nvs_close(h);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) { up = true; joining = false; why = 0; }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        uint8_t r = ((wifi_event_sta_disconnected_t *)data)->reason;
        if (r != WIFI_REASON_ASSOC_LEAVE) why = r;
        up = joining = false;
        retry_at = craft_ms() + 5000;
    }
}

static void join(void) {
    if (!cfg.ssid[0]) return;
    if (!started) {
        wifi_init_config_t c = WIFI_INIT_CONFIG_DEFAULT();
        esp_netif_init();
        esp_event_loop_create_default();
        netif = esp_netif_create_default_wifi_sta();
        esp_netif_set_hostname(netif, id_name());
        if (esp_wifi_init(&c) != ESP_OK) return;
        esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
        esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
        esp_wifi_set_storage(WIFI_STORAGE_RAM);         // the settings are ours to keep
        esp_wifi_set_mode(WIFI_MODE_STA);
        esp_wifi_start();
        // With Bluetooth on the same radio the driver insists on modem sleep; it costs some latency
        esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
        started = true;
    }
    wifi_config_t w = { .sta = { .threshold.authmode = cfg.pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN, .sae_pwe_h2e = WPA3_SAE_PWE_BOTH } };
    memcpy(w.sta.ssid, cfg.ssid, strnlen(cfg.ssid, sizeof w.sta.ssid));
    memcpy(w.sta.password, cfg.pass, strnlen(cfg.pass, sizeof w.sta.password));
    esp_wifi_set_config(WIFI_IF_STA, &w);
    memset(&w, 0, sizeof w);
    joining = true;
    retry_at = craft_ms() + 5000;
    if (esp_wifi_connect() != ESP_OK) joining = false;
}

static void drop_client(void) {
    if (client >= 0) close(client);
    client = -1;
}

static void tcp_sink(const void *data, size_t n) {
    const char *p = data;
    const uint32_t from = craft_ms();
    while (n && client >= 0) {
        int k = send(client, p, n, MSG_DONTWAIT);
        if (k > 0) { p += k; n -= (size_t)k; continue; }
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != ENOMEM) { drop_client(); return; }
        if (craft_ms() - from > 2000) return;           // a client that does not read
        vTaskDelay(1);
    }
}

static int open_socket(int type) {
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(NET_PORT), .sin_addr.s_addr = htonl(INADDR_ANY) };
    int s = socket(AF_INET, type, 0), on = 1;
    if (s < 0) return -1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 || (type == SOCK_STREAM && listen(s, 1) != 0)) { close(s); return -1; }
    fcntl(s, F_SETFL, O_NONBLOCK);
    return s;
}

void net_init(void) {
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) { nvs_flash_erase(); nvs_flash_init(); }
    in.sink = tcp_sink;                                 // not trusted: anyone on the network can open the socket
    load_config();
    join();
}

void net_poll(void) {
    char b[256];
    if (!started) return;
    if (!up && !joining && cfg.ssid[0] && (int32_t)(craft_ms() - retry_at) >= 0) join();
    if (!up) { drop_client(); return; }
    if (server < 0) server = open_socket(SOCK_STREAM);
    if (finder < 0) finder = open_socket(SOCK_DGRAM);

    int s = server < 0 ? -1 : accept(server, NULL, NULL);
    if (s >= 0) {
        int on = 1;
        drop_client();
        client = s;
        in.len = 0;
        in.escape = false;
        fcntl(s, F_SETFL, O_NONBLOCK);
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
        setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
    }
    while (client >= 0) {
        int n = recv(client, b, sizeof b, 0);
        if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) drop_client();
        if (n <= 0) break;
        for (int i = 0; i < n; i++) craft_feed(&in, (uint8_t)b[i]);
    }

    struct sockaddr_in who;
    socklen_t len = sizeof who;
    int n = finder < 0 ? -1 : recvfrom(finder, b, sizeof b, 0, (struct sockaddr *)&who, &len);
    if (n >= 4 && n <= 8 && memcmp(b, "++id", 4) == 0) {
        n = id_line(b, sizeof b);
        sendto(finder, b, (size_t)n, 0, (struct sockaddr *)&who, len);
    }
}

bool net_set_wifi(const char *ssid, const char *pass) {
    config_t n = { 0 };
    strncpy(n.ssid, ssid, sizeof n.ssid - 1);
    strncpy(n.pass, pass, sizeof n.pass - 1);
    if (!save_config(&n)) return false;
    cfg = n;
    memset(&n, 0, sizeof n);
    drop_client();
    why = 0;
    if (started) esp_wifi_disconnect();
    up = joining = false;
    join();
    return true;
}

void net_status(char *buf, size_t n) {
    if (!cfg.ssid[0]) { snprintf(buf, n, "wifi off\n"); return; }
    if (up) {
        esp_netif_ip_info_t ip = { 0 };
        esp_netif_get_ip_info(netif, &ip);
        snprintf(buf, n, "wifi %s: up, " IPSTR " port %d%s\n", cfg.ssid, IP2STR(&ip.ip), NET_PORT, client >= 0 ? ", client connected" : "");
        return;
    }
    const uint8_t r = why;
    const char *s = r == WIFI_REASON_NO_AP_FOUND || r == WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD ? "network not found"
                  : r == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || r == WIFI_REASON_HANDSHAKE_TIMEOUT || r == WIFI_REASON_AUTH_FAIL ? "wrong password"
                  : r ? "failed" : "joining";
    if (r) snprintf(buf, n, "wifi %s: %s (%u)\n", cfg.ssid, s, r); else snprintf(buf, n, "wifi %s: %s\n", cfg.ssid, s);
}
