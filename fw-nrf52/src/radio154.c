// SPDX-License-Identifier: Apache-2.0
// The IEEE 802.15.4 radio of an nRF5340, as the application core sees it: it opens the shared block to the network
// core, lets that core run (its program, net/main.c, is written to the chip with this one), and gives ++radio:
//
//   ++radio                    the channel, whether it listens, and the counts
//   ++radio ch N               channel 11..26 (2405 + 5 (N - 11) MHz)
//   ++radio listen [on|off]    received frames as lines on this link, with what their header says
//   ++radio scan [ms]          the energy on every channel, ms on each (default 100)
//   ++radio power DBM          transmit power, 0 down to -40 dBm
//   ++radio send HEX           one frame as it goes on air, without its FCS (the radio adds it)
//
// A frame line: "rx ch15 -52dBm data seq 23 pan 1a2b 0x0001>0xffff ack secured thread len 41 HEX". The last word
// before len is a guess at what runs above the MAC: Thread (a secured MAC, a 6LoWPAN header, or a Thread beacon),
// Zigbee (a Zigbee network header or beacon), or nothing when the frame does not say.
#include <stdbool.h>
#include <string.h>

#include "craft.h"
#include "netcore.h"
#include "nrf52.h"
#include "radio154.h"

static bool running, listening;
static int channel = 15;
static uint32_t seq;
static craft_link_t rx_link;

static char *put(char *o, const char *s) { while (*s) *o++ = *s++; return o; }
static char *put_int(char *o, int v) {
    char t[12];
    int n = 0;
    unsigned u = v < 0 ? (unsigned)-v : (unsigned)v;
    if (v < 0) *o++ = '-';
    do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    while (n) *o++ = t[--n];
    return o;
}
static char *put_hex(char *o, uint32_t v, int digits) {
    for (int i = digits - 1; i >= 0; i--) *o++ = "0123456789abcdef"[(v >> (4 * i)) & 15];
    return o;
}

// Opens the shared block to the network core (it makes non-secure accesses), clears it, and lets the core out of
// reset. Its program says it runs by writing the magic word.
void radio154_init(void) {
    NRF_SPU->RAMREGION[NETCORE_SHM_REGION].PERM = SPU_RAMREGION_PERM_READ_Msk | SPU_RAMREGION_PERM_WRITE_Msk;
    memset((void *)NETCORE_SHM, 0, sizeof(netcore_shm_t));
    NRF_RESET->NETWORK.FORCEOFF = RESET_NETWORK_FORCEOFF_FORCEOFF_Release;
}

static bool ready(void) {
    if (running) return true;
    uint32_t t = craft_ms();
    while (craft_ms() - t < 300)
        if (NETCORE->magic == NETCORE_MAGIC) { running = true; return true; }
    return false;
}

// One command to the network core; its result, or -1000 when it does not answer in time
static int net(uint32_t cmd, int32_t arg, uint32_t wait_ms) {
    if (!ready()) return -1000;
    netcore_shm_t *s = NETCORE;
    s->cmd = cmd;
    s->arg = arg;
    __DMB();
    s->cmd_seq = ++seq;
    uint32_t t = craft_ms();
    while (s->done_seq != seq)
        if (craft_ms() - t > wait_ms) return -1000;
    return s->result;
}

bool radio154_temp(int *quarters) {
    int r = net(NETCORE_TEMP, 0, 100);
    if (r == -1000) return false;
    *quarters = r;
    return true;
}

static const char *no_core = "error: the network core does not answer: write its program (<name>_net.hex) too\n";

// ---- reading a frame's MAC header (IEEE 802.15.4-2006/2015)

static int addr_len(int mode) { return mode == 2 ? 2 : mode == 3 ? 8 : 0; }

static char *put_addr(char *o, const uint8_t *p, int mode) {
    if (mode == 2) { o = put(o, "0x"); return put_hex(o, (uint32_t)(p[0] | p[1] << 8), 4); }
    for (int i = 7; i >= 0; i--) o = put_hex(o, p[i], 2);    // the long address, most significant byte first
    return o;
}

static char *describe(char *o, const uint8_t *f, int n) {
    static const char *const types[] = { "beacon", "data", "ack", "cmd", "reserved", "multipurpose", "frag", "ext" };
    if (n < 3) return put(o, "short");
    uint16_t fc = (uint16_t)(f[0] | f[1] << 8);
    int type = fc & 7, secured = (fc >> 3) & 1, ack = (fc >> 5) & 1, compress = (fc >> 6) & 1;
    int dmode = (fc >> 10) & 3, version = (fc >> 12) & 3, smode = (fc >> 14) & 3;
    o = put(o, types[type]);
    o = put(o, " seq ");
    o = put_int(o, f[2]);
    int i = 3;
    const uint8_t *pan = NULL, *dst = NULL, *src = NULL;
    if (dmode) { pan = f + i; i += 2; dst = f + i; i += addr_len(dmode); }
    if (smode) {
        if (!compress || !dmode) { if (!pan) pan = f + i; i += 2; }
        src = f + i;
        i += addr_len(smode);
    }
    if (i > n) return put(o, " (header cut short)");
    if (pan) { o = put(o, " pan "); o = put_hex(o, (uint32_t)(pan[0] | pan[1] << 8), 4); }
    if (src || dst) {
        *o++ = ' ';
        if (src) o = put_addr(o, src, smode);
        *o++ = '>';
        if (dst) o = put_addr(o, dst, dmode);
    }
    if (ack) o = put(o, " ack");
    if (secured) o = put(o, " secured");
    const uint8_t *pl = f + i;
    int pn = n - i;
    const char *what = NULL;
    if (type == 0 && pn >= 5) {         // a beacon: superframe (2), GTS (1), pending addresses (1), then its payload
        int at = 4;
        if (pl[2] & 7) at = pn;         // GTS fields present: not read here
        if (at < pn) what = pl[at] == 0x00 ? "zigbee" : pl[at] == 0x03 ? "thread" : NULL;
    } else if (type == 1 && secured && version >= 1) {
        what = "thread";                // Zigbee leaves the MAC unsecured and secures its network layer instead
    } else if (type == 1 && pn >= 2 && !secured) {
        uint8_t b = pl[0];
        if ((b & 0xE0) == 0x60 || b == 0x41 || (b & 0xC0) == 0x80) what = "6lowpan";
        else if (((b >> 2) & 0xF) == 2 && (b & 3) <= 1) what = "zigbee";
    }
    if (what) { *o++ = ' '; o = put(o, what); }
    return o;
}

void radio154_poll(void) {
    if (!running) return;
    netcore_shm_t *s = NETCORE;
    while (s->tail != s->head) {
        __DMB();
        netcore_frame_t *f = &s->ring[s->tail];
        if (rx_link && listening) {
            int n = (f->phr & 0x7F) - 2;            // without the FCS
            if (n < 0) n = 0;
            char line[48 + 90 + 2 * 125 + 4], *o = line;
            o = put(o, "rx ch");
            o = put_int(o, f->channel);
            *o++ = ' ';
            o = put_int(o, f->rssi);
            o = put(o, "dBm ");
            if (!f->crc_ok) o = put(o, "bad-crc ");
            o = describe(o, f->psdu, n);
            o = put(o, " len ");
            o = put_int(o, n);
            *o++ = ' ';
            for (int i = 0; i < n; i++) o = put_hex(o, f->psdu[i], 2);
            o = put(o, "\n");
            *o = 0;
            craft_send(rx_link, line);
        }
        s->tail = (s->tail + 1) % NETCORE_RING;
    }
}

// ---- ++radio

static bool word(const char **a, const char *w) {
    size_t n = strlen(w);
    if (strncmp(*a, w, n) || ((*a)[n] && (*a)[n] != ' ')) return false;
    *a += n;
    while (**a == ' ') (*a)++;
    return true;
}
static bool num(const char **a, int *v) {
    const char *p = *a;
    bool neg = *p == '-';
    if (neg) p++;
    if (*p < '0' || *p > '9') return false;
    int x = 0;
    while (*p >= '0' && *p <= '9') x = x * 10 + (*p++ - '0');
    *v = neg ? -x : x;
    while (*p == ' ') p++;
    *a = p;
    return true;
}
static int hexval(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static const char help[] =
    "++radio (IEEE 802.15.4 on the network core): ch N (11..26) | listen [on|off] | scan [ms] | power DBM (0..-40) | "
    "send HEX (a frame without its FCS)\n";

static void status(void) {
    netcore_shm_t *s = NETCORE;
    char b[160], *o = b;
    o = put(o, "802.15.4 ch ");
    o = put_int(o, channel);
    o = put(o, listening ? ", listening" : ", not listening");
    o = put(o, ", received ");
    o = put_int(o, (int)s->received);
    o = put(o, ", bad crc ");
    o = put_int(o, (int)s->bad_crc);
    o = put(o, ", dropped ");
    o = put_int(o, (int)s->dropped);
    o = put(o, ", sent ");
    o = put_int(o, (int)s->sent);
    o = put(o, "\n");
    *o = 0;
    craft_reply(b);
}

void radio154_command(const char *a) {
    if (!a) a = "";
    if (!ready()) { craft_reply(no_core); return; }
    if (!*a) { status(); return; }
    if (word(&a, "help")) { craft_reply(help); return; }
    int v, r;
    if (word(&a, "ch")) {
        if (!num(&a, &v) || v < 11 || v > 26) { craft_reply("error: a channel 11..26\n"); return; }
        r = net(NETCORE_CHANNEL, v, 100);
        if (r < 0) { craft_reply(r == -1000 ? no_core : "error: the network core refused it\n"); return; }
        channel = v;
        craft_reply("ok\n");
        return;
    }
    if (word(&a, "listen")) {
        bool on = !word(&a, "off");
        r = net(NETCORE_LISTEN, on, 100);
        if (r == -1000) { craft_reply(no_core); return; }
        listening = on;
        rx_link = on ? craft_link() : NULL;
        craft_reply(on ? "ok, listening: frames come as \"rx chN -NNdBm TYPE ...\" lines\n" : "ok, not listening\n");
        return;
    }
    if (word(&a, "scan")) {
        int ms = 100;
        if (*a && (!num(&a, &ms) || ms < 1 || ms > 1000)) { craft_reply("error: 1..1000 ms a channel\n"); return; }
        r = net(NETCORE_SCAN, ms, 16u * (uint32_t)ms + 500u);
        if (r < 0) { craft_reply(no_core); return; }
        char b[16 * 22 + 40], *o = b;
        o = put(o, "scan, strongest/mean dBm:");
        for (int i = 0; i < 16; i++) {
            o = put(o, " ");
            o = put_int(o, 11 + i);
            o = put(o, ":");
            o = put_int(o, NETCORE->level[i]);
            o = put(o, "/");
            o = put_int(o, NETCORE->mean[i]);
        }
        o = put(o, "\n");
        *o = 0;
        craft_reply(b);
        return;
    }
    if (word(&a, "power")) {
        if (!num(&a, &v)) { craft_reply("error: dBm, 0 down to -40\n"); return; }
        r = net(NETCORE_POWER, v, 100);
        craft_reply(r == -1000 ? no_core : r < 0 ? "error: 0 .. -8, -12, -16, -20 or -40 dBm\n" : "ok\n");
        return;
    }
    if (word(&a, "send")) {
        netcore_shm_t *s = NETCORE;
        int n = 0;
        while (a[0] && a[1] && hexval(a[0]) >= 0 && hexval(a[1]) >= 0 && n < 125) {
            s->data[1 + n++] = (uint8_t)(hexval(a[0]) << 4 | hexval(a[1]));
            a += 2;
        }
        if (n < 3 || *a) { craft_reply("error: the frame in hex, 3..125 bytes, without its FCS\n"); return; }
        s->data[0] = (uint8_t)n;
        r = net(NETCORE_SEND, 0, 100);
        craft_reply(r == -1000 ? no_core : r < 0 ? "error: not sent\n" : "ok, sent\n");
        return;
    }
    craft_reply(help);
}
