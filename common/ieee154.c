// SPDX-License-Identifier: Apache-2.0
// An IEEE 802.15.4 radio on the line protocol:
//
//   ++radio                    the channel, whether it listens, and the counts
//   ++radio ch N               channel 11..26 (2405 + 5 (N - 11) MHz)
//   ++radio listen [on|off]    received frames as lines on this link, with what their header says
//   ++radio scan [ms]          the energy on every channel, ms on each (default 100)
//   ++radio power DBM          transmit power
//   ++radio send HEX           one frame as it goes on air, without its FCS (the radio adds it)
//
// A frame line: "rx ch15 -52dBm data seq 23 pan 1a2b 0x0001>0xffff ack secured thread len 41 HEX". The last word
// before len is a guess at what runs above the MAC: Thread (a secured MAC, or a Thread beacon), 6LoWPAN, Zigbee (its
// network header or beacon), or nothing when the frame does not say.
#include <string.h>

#include "craft.h"
#include "ieee154.h"

__attribute__((weak)) const char *ieee154_hw_no_scan;     // not const: a weak constant may be folded where it is read

#define MAX_FRAME 125                   // 127 bytes on air, two of them the FCS

static bool listening;
static int channel = 15;
static uint32_t received, bad_crc, sent;
static craft_link_t rx_link;

static char *put(char *o, const char *s) { while (*s) *o++ = *s++; return o; }
static char *put_int(char *o, int v) {
    char t[12];
    int n = 0;
    unsigned u = v < 0 ? 0u - (unsigned)v : (unsigned)v;
    if (v < 0) *o++ = '-';
    do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    while (n) *o++ = t[--n];
    return o;
}
static char *put_hex(char *o, uint32_t v, int digits) {
    for (int i = digits - 1; i >= 0; i--) *o++ = "0123456789abcdef"[(v >> (4 * i)) & 15];
    return o;
}

// ---- reading a frame's MAC header (IEEE 802.15.4-2006 and -2015)

static int addr_len(int mode) { return mode == 2 ? 2 : mode == 3 ? 8 : 0; }

static char *put_addr(char *o, const uint8_t *p, int mode) {
    if (mode == 2) return put_hex(put(o, "0x"), (uint32_t)(p[0] | p[1] << 8), 4);
    for (int i = 7; i >= 0; i--) o = put_hex(o, p[i], 2);       // the long address, most significant byte first
    return o;
}

char *ieee154_describe(char *o, const uint8_t *f, int n) {
    static const char *const types[] = { "beacon", "data", "ack", "cmd", "reserved", "multipurpose", "frag", "ext" };
    static const char *const cmds[] = { "", "assoc-req", "assoc-resp", "disassoc", "data-req", "panid-conflict",
                                        "orphan", "beacon-req", "realign", "gts-req" };
    if (n < 3) return put(o, "short");
    int fc = f[0] | f[1] << 8, type = fc & 7;
    o = put(o, types[type]);
    if (type > 3) return o;                                     // another header than the four common types have
    int secured = (fc >> 3) & 1, ack = (fc >> 5) & 1, compress = (fc >> 6) & 1;
    int dmode = (fc >> 10) & 3, version = (fc >> 12) & 3, smode = (fc >> 14) & 3;
    if (dmode == 1 || smode == 1 || version == 3) return put(o, " (unknown header)");
    int i = 2;
    if (!(version == 2 && (fc & 0x100))) {                      // the 2015 header may leave the number out
        o = put(o, " seq ");
        o = put_int(o, f[i++]);
    }
    bool dpan, span;
    if (version < 2) {
        dpan = dmode;
        span = smode && !(compress && dmode);
    } else if (dmode == 3 && smode == 3) {                      // the 2015 header's table of PAN ids
        dpan = !compress;
        span = false;
    } else if (dmode && smode) {
        dpan = true;
        span = !compress;
    } else {
        dpan = dmode ? !compress : !smode && compress;
        span = smode && !compress;
    }
    const uint8_t *pan = 0, *dst = 0, *src = 0;
    if (dpan) { pan = f + i; i += 2; }
    if (dmode) { dst = f + i; i += addr_len(dmode); }
    if (span) { if (!pan) pan = f + i; i += 2; }
    if (smode) { src = f + i; i += addr_len(smode); }
    if (i > n) return put(o, " (header cut short)");
    if (pan) o = put_hex(put(o, " pan "), (uint32_t)(pan[0] | pan[1] << 8), 4);
    if (src || dst) {
        *o++ = ' ';
        if (src) o = put_addr(o, src, smode);
        *o++ = '>';
        if (dst) o = put_addr(o, dst, dmode);
    }
    if (ack) o = put(o, " ack");
    if (secured) o = put(o, " secured");
    if (version == 2 && (fc & 0x200)) return put(o, " ie");     // information elements come first: not read here
    const uint8_t *pl = f + i;
    int pn = n - i;
    const char *what = 0;
    if (type == 0 && pn >= 5) {         // a beacon: superframe (2), GTS (1), pending addresses (1), then its payload
        if (!(pl[2] & 7) && !pl[3]) what = pl[4] == 0x00 ? "zigbee" : pl[4] == 0x03 ? "thread" : 0;
    } else if (type == 1 && secured && version >= 1) {
        what = "thread";                // Zigbee leaves the MAC unsecured and secures its network layer instead
    } else if (type == 1 && pn >= 2 && !secured) {
        uint8_t b = pl[0];
        if ((b & 0xe0) == 0x60 || b == 0x41 || (b & 0xc0) == 0x80) what = "6lowpan";
        else if (((b >> 2) & 15) == 2 && (b & 3) <= 1) what = "zigbee";
    } else if (type == 3 && pn >= 1 && !secured && pl[0] < sizeof cmds / sizeof cmds[0]) {
        what = cmds[pl[0]];
    }
    if (what && *what) { *o++ = ' '; o = put(o, what); }
    return o;
}

void ieee154_frame(int ch, int dbm, bool crc_ok, const uint8_t *f, int n) {
    if (!listening) return;
    received++;
    if (!crc_ok) bad_crc++;
    if (n > MAX_FRAME) n = MAX_FRAME;
    static char line[40 + IEEE154_DESCRIBE + 2 * MAX_FRAME + 4];
    char *o = put_int(put(line, "rx ch"), ch);
    *o++ = ' ';
    o = put(put_int(o, dbm), "dBm ");
    if (!crc_ok) o = put(o, "bad-crc ");
    o = ieee154_describe(o, f, n);
    o = put_int(put(o, " len "), n);
    *o++ = ' ';
    for (int i = 0; i < n; i++) o = put_hex(o, f[i], 2);
    *o++ = '\n';
    *o = 0;
    craft_send(rx_link, line);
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
    while (*p >= '0' && *p <= '9' && x < 100000) x = x * 10 + (*p++ - '0');
    if (*p && *p != ' ') return false;
    *v = neg ? -x : x;
    while (*p == ' ') p++;
    *a = p;
    return !*p;
}
static int hexval(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static void status(void) {
    char b[160], *o = put_int(put(b, "802.15.4 ch "), channel);
    o = put(o, listening ? ", listening" : ", not listening");
    o = put_int(put(o, ", received "), (int)received);
    o = put_int(put(o, ", bad crc "), (int)bad_crc);
    o = put_int(put(o, ", dropped "), (int)ieee154_hw_dropped());
    o = put_int(put(o, ", sent "), (int)sent);
    *put(o, "\n") = 0;
    craft_reply(b);
}

static void scan(int ms) {
    if (ieee154_hw_no_scan) { craft_reply(ieee154_hw_no_scan); return; }
    char b[16 * 14 + 40], *o = put(b, "scan, strongest/mean dBm:");
    for (int ch = 11; ch <= 26; ch++) {
        int strongest, mean;
        if (!ieee154_hw_energy(ch, ms, &strongest, &mean)) { craft_reply(ieee154_hw_error); return; }
        *o++ = ' ';
        o = put_int(o, ch);
        *o++ = ':';
        o = put_int(o, strongest);
        *o++ = '/';
        o = put_int(o, mean);
    }
    *put(o, "\n") = 0;
    craft_reply(b);
}

void ieee154_command(const char *a) {
    int v;
    if (!a) a = "";
    if (word(&a, "help")) {
        craft_reply("++radio (IEEE 802.15.4): ch N (11..26) | listen [on|off] | scan [ms] | power DBM (");
        craft_reply(ieee154_hw_powers);
        craft_reply(") | send HEX (a frame without its FCS)\n");
    } else if (!ieee154_hw_ready()) {
        craft_reply(ieee154_hw_error);
    } else if (!*a) {
        status();
    } else if (word(&a, "ch")) {
        if (!num(&a, &v) || v < 11 || v > 26) { craft_reply("error: a channel 11..26\n"); return; }
        if (!ieee154_hw_channel(v)) { craft_reply(ieee154_hw_error); return; }
        channel = v;
        craft_reply("ok\n");
    } else if (word(&a, "listen")) {
        bool on = !word(&a, "off");
        if (on) word(&a, "on");
        if (*a) { craft_reply("error: ++radio listen [on|off]\n"); return; }
        if (!ieee154_hw_listen(on)) { craft_reply(ieee154_hw_error); return; }
        listening = on;
        rx_link = on ? craft_link() : 0;
        craft_reply(on ? "ok, listening: frames come as \"rx chN -NNdBm TYPE ...\" lines\n" : "ok, not listening\n");
    } else if (word(&a, "scan")) {
        int ms = 100;
        if (*a && (!num(&a, &ms) || ms < 1 || ms > 1000)) { craft_reply("error: 1..1000 ms a channel\n"); return; }
        scan(ms);
    } else if (word(&a, "power")) {
        if (num(&a, &v) && ieee154_hw_power(v)) { craft_reply("ok\n"); return; }
        craft_reply("error: dBm, one of ");
        craft_reply(ieee154_hw_powers);
        craft_reply("\n");
    } else if (word(&a, "send")) {
        uint8_t f[MAX_FRAME];
        int n = 0;
        while (n < MAX_FRAME && hexval(a[0]) >= 0 && hexval(a[1]) >= 0) {
            f[n++] = (uint8_t)(hexval(a[0]) << 4 | hexval(a[1]));
            a += 2;
        }
        if (n < 3 || *a) { craft_reply("error: the frame in hex, 3..125 bytes, without its FCS\n"); return; }
        if (!ieee154_hw_send(f, n)) { craft_reply("error: not sent\n"); return; }
        sent++;
        craft_reply("ok, sent\n");
    } else {
        craft_reply("error: ++radio help\n");
    }
}
