// SPDX-License-Identifier: Apache-2.0
// Enhanced ShockBurst on the nRF52's radio, as an nRF24L01+ talks (esb.h).
//
// Sending is done in place: esb_send() waits for the packet to go and for its acknowledgement, timing the wait on
// TIMER0. Receiving runs on the radio's interrupt, since an acknowledgement has to leave within a few hundred
// microseconds of the packet's end, whatever the main loop is doing.
//
// The packet in RAM, with the dynamic length: a byte of length (6 bits on air), a byte of S1 (3 bits on air: the
// packet id in the upper two, the acknowledge flag in the lowest), the payload. The nRF24L01+'s data sheet calls that
// bit NO_ACK, but the chip sends it the other way round: 1 asks for an acknowledgement, 0 for none. Some copies of
// the chip follow the data sheet instead: datasheet_noack talks to those. With ENDIAN big these go on air
// most significant bit first, as an nRF24 sends them. With a fixed length the RAM holds the payload alone.
#include <string.h>

#include "craft.h"
#include "esb.h"
#include "nrf.h"

// ---- the address

static uint8_t rev8(uint8_t b) { return (uint8_t)(__RBIT(b) >> 24); }

// The radio sends the address as one number of BASE0 and PREFIX0 (PREFIX0 the most significant byte), least
// significant bit first; with fewer than four base bytes it takes BASE0's upper ones. An nRF24 sends its address
// most significant byte first, each byte most significant bit first. So the byte sent first (the address's last)
// goes bit-reversed into the lowest base byte in use, and the address's first byte, sent last, into PREFIX0.
static void set_address(const uint8_t *a, uint8_t n) {
    uint8_t nb = (uint8_t)(n - 1);
    uint32_t base = 0;
    for (uint8_t j = 0; j < nb; j++) base |= (uint32_t)rev8(a[n - 1 - j]) << (8 * (4 - nb + j));
    NRF_RADIO->BASE0 = base;
    NRF_RADIO->PREFIX0 = rev8(a[0]);
}

// ---- state

static esb_config_t cfg;
static bool configured, listening;
static esb_counts_t counts;
static uint8_t tx_pid;
static uint8_t txbuf[2 + ESB_MAX_PAYLOAD], rxbuf[2 + ESB_MAX_PAYLOAD], ackbuf[2];

#define QUEUE 4
static esb_packet_t queue[QUEUE];
static volatile uint8_t q_head, q_tail;     // the interrupt writes at head, the main loop reads at tail

static enum { IDLE, RX, ACK_TX } state;
static int last_pid = -1;
static uint32_t last_crc;

static inline uint32_t now_us(void) {
    NRF_TIMER0->TASKS_CAPTURE[0] = 1;
    return NRF_TIMER0->CC[0];
}

static void radio_off(void) {
    NRF_RADIO->SHORTS = 0;
    if (NRF_RADIO->STATE == RADIO_STATE_STATE_Disabled) { NRF_RADIO->EVENTS_DISABLED = 0; return; }
    NRF_RADIO->EVENTS_DISABLED = 0;
    NRF_RADIO->TASKS_DISABLE = 1;
    while (!NRF_RADIO->EVENTS_DISABLED) {}
    NRF_RADIO->EVENTS_DISABLED = 0;
}

static void rx_start(void) {
    NRF_RADIO->PACKETPTR = (uint32_t)rxbuf;
    NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_END_DISABLE_Msk |
                        RADIO_SHORTS_ADDRESS_RSSISTART_Msk | RADIO_SHORTS_DISABLED_RSSISTOP_Msk;
    NRF_RADIO->EVENTS_DISABLED = 0;
    state = RX;
    NRF_RADIO->INTENSET = RADIO_INTENSET_DISABLED_Msk;
    NVIC_ClearPendingIRQ(RADIO_IRQn);
    NVIC_EnableIRQ(RADIO_IRQn);
    NRF_RADIO->TASKS_RXEN = 1;
}

static void rx_stop(void) {
    NVIC_DisableIRQ(RADIO_IRQn);
    NRF_RADIO->INTENCLR = 0xffffffff;
    radio_off();
    state = IDLE;
}

// ---- configuration

void esb_defaults(esb_config_t *c) {
    memset(c, 0, sizeof *c);
    c->channel = 2;
    c->rate_k = 2000;
    c->addr_len = 5;
    c->crc = 2;
    c->dynamic = true;
    c->fixed_len = 32;
    c->ack = true;
    c->retries = 3;
    c->retry_us = 500;
    c->power_dbm = 0;
    memset(c->rx_addr, 0xe7, 5);
}

static bool power_ok(int8_t p) {
    static const int8_t ok[] = { 4, 3, 0, -4, -8, -12, -16, -20, -40 };
    for (unsigned i = 0; i < sizeof ok; i++) if (ok[i] == p) return true;
    return false;
}

static void apply(void) {
    NRF_RADIO->POWER = 1;
    NRF_RADIO->MODE = cfg.rate_k == 250 ? RADIO_MODE_MODE_Nrf_250Kbit
                    : cfg.rate_k == 1000 ? RADIO_MODE_MODE_Nrf_1Mbit : RADIO_MODE_MODE_Nrf_2Mbit;
    NRF_RADIO->FREQUENCY = cfg.channel;
    NRF_RADIO->TXPOWER = (uint8_t)cfg.power_dbm;
    if (cfg.dynamic)
        NRF_RADIO->PCNF0 = 6 << RADIO_PCNF0_LFLEN_Pos | 3 << RADIO_PCNF0_S1LEN_Pos;
    else
        NRF_RADIO->PCNF0 = 0;
    NRF_RADIO->PCNF1 = (uint32_t)(cfg.dynamic ? ESB_MAX_PAYLOAD : cfg.fixed_len) << RADIO_PCNF1_MAXLEN_Pos |
                       (uint32_t)(cfg.dynamic ? 0 : cfg.fixed_len) << RADIO_PCNF1_STATLEN_Pos |
                       (uint32_t)(cfg.addr_len - 1) << RADIO_PCNF1_BALEN_Pos |
                       RADIO_PCNF1_ENDIAN_Big << RADIO_PCNF1_ENDIAN_Pos;
    // the nRF24's CRC: CCITT, from all ones, over the address too
    NRF_RADIO->CRCCNF = cfg.crc << RADIO_CRCCNF_LEN_Pos | RADIO_CRCCNF_SKIPADDR_Include << RADIO_CRCCNF_SKIPADDR_Pos;
    NRF_RADIO->CRCINIT = cfg.crc == 2 ? 0xffff : 0xff;
    NRF_RADIO->CRCPOLY = cfg.crc == 2 ? 0x11021 : 0x107;
    NRF_RADIO->TXADDRESS = 0;
    NRF_RADIO->RXADDRESSES = 1;
    set_address(cfg.rx_addr, cfg.addr_len);
}

bool esb_configure(const esb_config_t *c) {
    if (c->channel > 125 || (c->rate_k != 250 && c->rate_k != 1000 && c->rate_k != 2000) ||
        c->addr_len < 3 || c->addr_len > 5 || (c->crc != 1 && c->crc != 2) ||
        (!c->dynamic && (c->fixed_len < 1 || c->fixed_len > ESB_MAX_PAYLOAD)) ||
        c->retries > 15 || c->retry_us < 250 || c->retry_us > 4000 || !power_ok(c->power_dbm))
        return false;
    if (!configured) {
        NRF_TIMER0->MODE = TIMER_MODE_MODE_Timer;
        NRF_TIMER0->BITMODE = TIMER_BITMODE_BITMODE_32Bit;
        NRF_TIMER0->PRESCALER = 4;          // 1 MHz
        NRF_TIMER0->TASKS_START = 1;
        NVIC_SetPriority(RADIO_IRQn, 1);
        configured = true;
    }
    bool was = listening;
    if (was) rx_stop();
    cfg = *c;
    apply();
    last_pid = -1;
    if (was) rx_start();
    return true;
}

static void ensure(void) {
    if (configured) return;
    esb_config_t c;
    esb_defaults(&c);
    esb_configure(&c);
}

// The settings in use: the defaults until the program sets its own, so a copy of them is always a valid start
const esb_config_t *esb_config(void) { ensure(); return &cfg; }
const esb_counts_t *esb_counts(void) { return &counts; }

// ---- receiving

void RADIO_IRQHandler(void) {
    if (!NRF_RADIO->EVENTS_DISABLED) return;
    NRF_RADIO->EVENTS_DISABLED = 0;
    if (state == ACK_TX) {                  // the acknowledgement has gone: listen again
        NRF_RADIO->PACKETPTR = (uint32_t)rxbuf;
        state = RX;
        NRF_RADIO->TASKS_RXEN = 1;
        return;
    }
    if (state != RX) return;
    if (NRF_RADIO->CRCSTATUS) {
        uint8_t len, pid = 0;
        bool noack = true;
        const uint8_t *d = rxbuf;
        if (cfg.dynamic) {
            len = rxbuf[0] & 0x3f;
            if (len > ESB_MAX_PAYLOAD) len = ESB_MAX_PAYLOAD;
            pid = (rxbuf[1] >> 1) & 3;
            noack = (rxbuf[1] & 1) == cfg.datasheet_noack;
            d = rxbuf + 2;
        } else len = cfg.fixed_len;
        uint32_t crc = NRF_RADIO->RXCRC;
        bool again = cfg.dynamic && pid == last_pid && crc == last_crc;   // a retry of what came: acknowledge only
        last_pid = pid;
        last_crc = crc;
        if (!again) {
            uint8_t h = q_head, next = (uint8_t)((h + 1) % QUEUE);
            if (next == q_tail) counts.dropped++;
            else {
                esb_packet_t *p = &queue[h];
                p->len = len;
                memcpy(p->data, d, len);
                p->rssi = (int8_t)-(int)NRF_RADIO->RSSISAMPLE;
                p->pid = pid;
                p->noack = noack;
                q_head = next;
                counts.received++;
            }
        }
        if (cfg.dynamic && cfg.ack && !noack) {
            ackbuf[0] = 0;
            ackbuf[1] = (uint8_t)(pid << 1 | cfg.datasheet_noack);   // the acknowledgement asks for none
            NRF_RADIO->PACKETPTR = (uint32_t)ackbuf;
            state = ACK_TX;
            NRF_RADIO->TASKS_TXEN = 1;
            return;
        }
    } else counts.bad_crc++;
    NRF_RADIO->TASKS_RXEN = 1;
}

void esb_listen(bool on) {
    ensure();
    if (on == listening) return;
    listening = on;
    if (on) rx_start();
    else rx_stop();
}

bool esb_listening(void) { return listening; }

bool esb_receive(esb_packet_t *p) {
    uint8_t t = q_tail;
    if (t == q_head) return false;
    *p = queue[t];
    q_tail = (uint8_t)((t + 1) % QUEUE);
    return true;
}

// ---- sending

static void wait_disabled(void) {
    while (!NRF_RADIO->EVENTS_DISABLED) {}
    NRF_RADIO->EVENTS_DISABLED = 0;
}

int esb_send(const uint8_t *addr, const void *data, uint8_t len, bool ack) {
    ensure();
    if (len > (cfg.dynamic ? ESB_MAX_PAYLOAD : cfg.fixed_len)) return -1;
    bool was = listening;
    if (was) rx_stop();
    set_address(addr, cfg.addr_len);
    bool want = cfg.dynamic && cfg.ack && ack;
    uint8_t *pl = txbuf;
    if (cfg.dynamic) {
        tx_pid = (uint8_t)((tx_pid + 1) & 3);
        txbuf[0] = len;
        txbuf[1] = (uint8_t)(tx_pid << 1 | (want != cfg.datasheet_noack));
        pl = txbuf + 2;
    } else memset(txbuf, 0, sizeof txbuf);  // a fixed length: the rest is zeros
    memcpy(pl, data, len);

    static uint8_t ackrx[2 + ESB_MAX_PAYLOAD];
    int result = -1;
    NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_END_DISABLE_Msk;
    counts.sent++;
    for (int t = 0; t <= (want ? cfg.retries : 0); t++) {
        NRF_RADIO->PACKETPTR = (uint32_t)txbuf;
        NRF_RADIO->EVENTS_DISABLED = 0;
        NRF_RADIO->TASKS_TXEN = 1;
        wait_disabled();
        if (!want) { result = 0; break; }
        NRF_RADIO->PACKETPTR = (uint32_t)ackrx;
        NRF_RADIO->EVENTS_ADDRESS = 0;
        NRF_RADIO->TASKS_RXEN = 1;
        uint32_t t0 = now_us();
        bool got = false;
        for (;;) {
            if (NRF_RADIO->EVENTS_DISABLED) {
                NRF_RADIO->EVENTS_DISABLED = 0;
                got = NRF_RADIO->CRCSTATUS;
                break;
            }
            // past the wait, unless an acknowledgement's address has come and the rest of it is on its way
            if (now_us() - t0 > cfg.retry_us && !NRF_RADIO->EVENTS_ADDRESS) { radio_off(); break; }
        }
        NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_END_DISABLE_Msk;
        if (got) { result = t + 1; break; }
    }
    if (want) { if (result > 0) counts.acked++; else counts.failed++; }
    set_address(cfg.rx_addr, cfg.addr_len);
    if (was) rx_start();
    return result;
}

// ---- a plain carrier: the radio, ready to send, sends the bare carrier until told to stop. Idle it would send the
// tone of a 1 (the centre plus the deviation); set to the centre, the carrier shows the radio's own frequency error.

void esb_carrier(uint32_t ms) {
    ensure();
    bool was = listening;
    if (was) rx_stop();
    NRF_RADIO->SHORTS = 0;
    uint32_t modecnf = NRF_RADIO->MODECNF0;
    NRF_RADIO->MODECNF0 = (modecnf & ~RADIO_MODECNF0_DTX_Msk) | RADIO_MODECNF0_DTX_Center << RADIO_MODECNF0_DTX_Pos;
    NRF_RADIO->EVENTS_READY = 0;
    NRF_RADIO->TASKS_TXEN = 1;
    uint32_t t0 = now_us();
    while (now_us() - t0 < ms * 1000) NRF_WDT->RR[0] = WDT_RR_RR_Reload;
    radio_off();
    NRF_RADIO->MODECNF0 = modecnf;
    if (was) rx_start();
}

// ---- the line command

static craft_link_t rx_link;

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = (char)(c | 0x20);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// Hex digits up to the next space into out; the number of bytes, or -1 if not whole bytes or too many.
static int hex_in(const char **s, uint8_t *out, int max) {
    const char *p = *s;
    int n = 0;
    while (*p && *p != ' ') {
        int h = hexval(p[0]), l = p[1] ? hexval(p[1]) : -1;
        if (h < 0 || l < 0 || n >= max) return -1;
        out[n++] = (uint8_t)(h << 4 | l);
        p += 2;
    }
    *s = p;
    return n;
}

static char *put(char *o, const char *s) { while (*s) *o++ = *s++; return o; }
static char *put_int(char *o, int v) {
    char b[12];
    int n = 0;
    unsigned u = v < 0 ? (unsigned)-v : (unsigned)v;
    if (v < 0) *o++ = '-';
    do { b[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    while (n) *o++ = b[--n];
    return o;
}
static char *put_hex(char *o, const uint8_t *d, int n) {
    static const char x[] = "0123456789abcdef";
    for (int i = 0; i < n; i++) { *o++ = x[d[i] >> 4]; *o++ = x[d[i] & 15]; }
    return o;
}

static void status(void) {
    char s[320], *o = s;
    o = put(o, "radio: channel ");
    o = put_int(o, cfg.channel);
    o = put(o, ", ");
    o = put_int(o, cfg.rate_k);
    o = put(o, " kbit/s, address ");
    o = put_hex(o, cfg.rx_addr, cfg.addr_len);
    o = put(o, ", CRC ");
    o = put_int(o, cfg.crc);
    if (cfg.dynamic) {
        o = put(o, ", dynamic length, acknowledgements ");
        if (cfg.ack) {
            o = put(o, "on (");
            o = put_int(o, cfg.retries);
            o = put(o, " retries, ");
            o = put_int(o, cfg.retry_us);
            o = put(o, " us)");
        } else o = put(o, "off");
    } else {
        o = put(o, ", fixed length ");
        o = put_int(o, cfg.fixed_len);
    }
    o = put(o, ", ");
    o = put_int(o, cfg.power_dbm);
    o = put(o, " dBm");
    if (cfg.datasheet_noack) o = put(o, ", no-acknowledge bit as copies of the chip have it");
    o = put(o, "; listening ");
    o = put(o, listening ? "yes" : "no");
    o = put(o, "; sent ");
    o = put_int(o, (int)counts.sent);
    o = put(o, ", acknowledged ");
    o = put_int(o, (int)counts.acked);
    o = put(o, ", not ");
    o = put_int(o, (int)counts.failed);
    o = put(o, ", received ");
    o = put_int(o, (int)counts.received);
    o = put(o, ", dropped ");
    o = put_int(o, (int)counts.dropped);
    o = put(o, ", bad CRC ");
    o = put_int(o, (int)counts.bad_crc);
    o = put(o, "\n");
    *o = 0;
    craft_reply(s);
}

static const char help[] =
    "++radio (its settings and counts)  ++radio set ch=0..125 rate=250|1000|2000 addr=HEX crc=1|2 dynamic=0|1 len=1..32 "
    "ack=0|1 retries=0..15 wait=250..4000 power=dBm clone=0|1 (the no-acknowledge bit as copies of the chip have it)  ++radio listen on|off (packets come as rx lines)  "
    "++radio send ADDR HEX [noack]  ++radio carrier [ms] (the bare carrier on the channel, for a test)  (addresses least significant byte first, as an nRF24's registers take them)\n";

static bool num(const char **s, int *v) {
    const char *p = *s;
    int sign = 1, n = 0, d = 0;
    if (*p == '-') { sign = -1; p++; }
    while (*p >= '0' && *p <= '9') { n = n * 10 + (*p++ - '0'); d++; }
    if (!d || (*p && *p != ' ')) return false;
    *v = sign * n;
    *s = p;
    return true;
}

static bool word(const char **s, const char *w) {
    size_t n = strlen(w);
    if (strncmp(*s, w, n) || ((*s)[n] && (*s)[n] != ' ')) return false;
    *s += n;
    return true;
}

static void skip(const char **s) { while (**s == ' ') (*s)++; }

static void set_command(const char *a) {
    esb_config_t c = cfg;
    while (skip(&a), *a) {
        const char *eq = strchr(a, '=');
        if (!eq) break;
        size_t k = (size_t)(eq - a);
        const char *v = eq + 1;
        int n = 0;
        bool ok;
#define KEY(name) (k == sizeof name - 1 && !strncmp(a, name, k))
        if (KEY("addr")) {
            uint8_t b[5];
            int m = hex_in(&v, b, 5);
            ok = m >= 3;
            if (ok) { c.addr_len = (uint8_t)m; memcpy(c.rx_addr, b, (size_t)m); }
        } else {
            ok = num(&v, &n);
            if (!ok) {}
            else if (KEY("ch")) c.channel = (uint8_t)n;
            else if (KEY("rate")) c.rate_k = (uint16_t)n;
            else if (KEY("crc")) c.crc = (uint8_t)n;
            else if (KEY("dynamic")) c.dynamic = n != 0;
            else if (KEY("len")) c.fixed_len = (uint8_t)n;
            else if (KEY("ack")) c.ack = n != 0;
            else if (KEY("retries")) c.retries = (uint8_t)n;
            else if (KEY("wait")) c.retry_us = (uint16_t)n;
            else if (KEY("power")) c.power_dbm = (int8_t)n;
            else if (KEY("clone")) c.datasheet_noack = n != 0;
            else ok = false;
        }
#undef KEY
        if (!ok) { craft_reply("error: a setting it does not know, or its value\n"); return; }
        a = v;
    }
    if (*a) { craft_reply("error: settings go as name=value\n"); return; }
    if (!esb_configure(&c)) { craft_reply("error: a value out of range\n"); return; }
    status();
}

void esb_command(const char *a) {
    ensure();
    if (!a || !*a) { status(); return; }
    if (word(&a, "help")) { craft_reply(help); return; }
    if (word(&a, "set")) { set_command(a); return; }
    if (word(&a, "listen")) {
        skip(&a);
        bool on = !word(&a, "off");
        rx_link = on ? craft_link() : NULL;
        esb_listen(on);
        craft_reply(on ? "ok, listening: packets come as \"rx HEX rssi -NN pid N\" lines\n" : "ok, not listening\n");
        return;
    }
    if (word(&a, "send")) {
        uint8_t addr[5], d[ESB_MAX_PAYLOAD];
        skip(&a);
        if (hex_in(&a, addr, 5) != cfg.addr_len) { craft_reply("error: the address, as many bytes as the setting\n"); return; }
        skip(&a);
        int n = hex_in(&a, d, ESB_MAX_PAYLOAD);
        if (n < 0) { craft_reply("error: the payload in hex, at most 32 bytes\n"); return; }
        skip(&a);
        bool noack = word(&a, "noack");
        int r = esb_send(addr, d, (uint8_t)n, !noack);
        char s[64], *o = s;
        if (r > 0) { o = put(o, "ok, acknowledged on try "); o = put_int(o, r); }
        else if (r == 0) o = put(o, "ok, sent");
        else o = put(o, "error: no acknowledgement");
        o = put(o, "\n");
        *o = 0;
        craft_reply(s);
        return;
    }
    if (word(&a, "carrier")) {
        skip(&a);
        int ms = 1000;
        if (*a && (!num(&a, &ms) || ms < 1 || ms > 4000)) { craft_reply("error: 1..4000 ms\n"); return; }
        esb_carrier((uint32_t)ms);
        craft_reply("ok, the carrier was on\n");
        return;
    }
    craft_reply(help);
}

void esb_poll(void) {
    if (!rx_link) return;
    esb_packet_t p;
    while (esb_receive(&p)) {
        char s[120], *o = s;
        o = put(o, "rx ");
        o = put_hex(o, p.data, p.len);
        o = put(o, " rssi ");
        o = put_int(o, p.rssi);
        if (cfg.dynamic) {
            o = put(o, " pid ");
            o = put_int(o, p.pid);
            if (p.noack) o = put(o, " noack");
        }
        o = put(o, "\n");
        *o = 0;
        craft_send(rx_link, s);
    }
}
