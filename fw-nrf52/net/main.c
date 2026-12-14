// SPDX-License-Identifier: Apache-2.0
// The network core of an nRF5340 as craftcore's IEEE 802.15.4 radio: it receives frames on one channel, measures
// the channels' energy, sends a frame, and reads the chip's temperature, as the application core asks through the
// shared block (src/netcore.h). Everything is polled: no interrupts, so the program is its own small loop.
//
// The radio in IEEE 802.15.4 mode at 250 kbit/s: a 32-bit zero preamble and the SFD 0xA7 the standard gives, the
// length byte, then the frame, its last two bytes the FCS (CRC-16 ITU-T, from zero, over the frame after the length
// byte). This is the PHY under Thread and Zigbee alike; what is above it is the application core's to read.
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "nrf.h"
#include "netcore.h"

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
int main(void);

void __attribute__((noreturn)) Reset_Handler(void) {
    for (uint32_t *s = &_sidata, *d = &_sdata; d < &_edata;) *d++ = *s++;
    for (uint32_t *d = &_sbss; d < &_ebss;) *d++ = 0;
    SystemInit();
    main();
    for (;;) {}
}
void Default_Handler(void) { for (;;) {} }

// The core's sixteen entries; the program enables no interrupts of the chip
__attribute__((section(".vectors"), used)) const void *const craft_vectors[16] = {
    &_estack, Reset_Handler, Default_Handler, Default_Handler, Default_Handler, Default_Handler, Default_Handler, 0,
    0, 0, 0, Default_Handler, Default_Handler, 0, Default_Handler, Default_Handler,
};

#define RADIO NRF_RADIO_NS
#define CLOCK NRF_CLOCK_NS
#define TIMER NRF_TIMER0_NS
#define THERMO NRF_TEMP_NS

static uint8_t buf[128];                // the radio's EasyDMA reaches the network core's own RAM only
static uint8_t channel = 15;
static bool listening;

static uint32_t now_us(void) {
    TIMER->TASKS_CAPTURE[0] = 1;
    return TIMER->CC[0];
}

static void disable(void) {
    RADIO->SHORTS = 0;
    RADIO->EVENTS_DISABLED = 0;
    RADIO->TASKS_DISABLE = 1;
    while (!RADIO->EVENTS_DISABLED) {}
    RADIO->EVENTS_DISABLED = 0;
}

static void set_channel(uint8_t ch) {
    channel = ch;
    RADIO->FREQUENCY = 5u * (ch - 10u);     // 2405 MHz + 5 MHz per channel above 11
}

static void radio_init(void) {
    CLOCK->EVENTS_HFCLKSTARTED = 0;
    CLOCK->TASKS_HFCLKSTART = 1;        // the crystal: the radio wants it
    while (!CLOCK->EVENTS_HFCLKSTARTED) {}
    TIMER->MODE = TIMER_MODE_MODE_Timer;
    TIMER->BITMODE = TIMER_BITMODE_BITMODE_32Bit;
    TIMER->PRESCALER = 4;               // 16 MHz / 16: microseconds
    TIMER->TASKS_START = 1;

    RADIO->POWER = 1;
    RADIO->MODE = RADIO_MODE_MODE_Ieee802154_250Kbit;
    RADIO->PCNF0 = 8u << RADIO_PCNF0_LFLEN_Pos | RADIO_PCNF0_PLEN_32bitZero << RADIO_PCNF0_PLEN_Pos |
                   RADIO_PCNF0_CRCINC_Include << RADIO_PCNF0_CRCINC_Pos;
    RADIO->PCNF1 = 127u << RADIO_PCNF1_MAXLEN_Pos;
    RADIO->CRCCNF = 2u << RADIO_CRCCNF_LEN_Pos | RADIO_CRCCNF_SKIPADDR_Ieee802154 << RADIO_CRCCNF_SKIPADDR_Pos;
    RADIO->CRCPOLY = 0x11021;
    RADIO->CRCINIT = 0;
    RADIO->SFD = 0xA7;
    RADIO->TXPOWER = RADIO_TXPOWER_TXPOWER_0dBm;
    RADIO->PACKETPTR = (uint32_t)buf;
    set_channel(channel);
}

// Receiving: RXEN, then START at READY and an RSSI sample at the address (the SFD here); after each frame START
// again, by hand, once the frame is copied out
static void rx_start(void) {
    disable();
    RADIO->PACKETPTR = (uint32_t)buf;
    RADIO->EVENTS_END = 0;
    RADIO->SHORTS = RADIO_SHORTS_RXREADY_START_Msk | RADIO_SHORTS_ADDRESS_RSSISTART_Msk;
    RADIO->TASKS_RXEN = 1;
}

static void rx_poll(void) {
    if (!RADIO->EVENTS_END) return;
    RADIO->EVENTS_END = 0;
    netcore_shm_t *s = NETCORE;
    bool ok = RADIO->CRCSTATUS != 0;
    uint8_t len = buf[0] & 0x7F;
    if (ok) s->received++; else s->bad_crc++;
    uint32_t h = s->head, next = (h + 1) % NETCORE_RING;
    if (next == s->tail) s->dropped++;  // the application core has not read the ring: this frame is lost
    else if (len >= 3) {
        netcore_frame_t *f = &s->ring[h];
        memcpy(&f->phr, buf, 1u + len);
        f->rssi = (int8_t)-(int)RADIO->RSSISAMPLE;
        f->channel = channel;
        f->crc_ok = ok;
        f->us = now_us();
        __DMB();
        s->head = next;
    }
    RADIO->TASKS_START = 1;             // the radio stays in RX: on to the next frame
}

// The energy on each channel: RSSI samples for ms milliseconds, the strongest and the mean
static void scan(int ms) {
    netcore_shm_t *s = NETCORE;
    uint8_t keep = channel;
    for (uint8_t ch = 11; ch <= 26; ch++) {
        disable();
        set_channel(ch);
        RADIO->EVENTS_READY = 0;
        RADIO->TASKS_RXEN = 1;
        while (!RADIO->EVENTS_READY) {}
        int best = -127, sum = 0, n = 0;
        uint32_t t = now_us();
        while (now_us() - t < (uint32_t)ms * 1000u) {
            RADIO->EVENTS_RSSIEND = 0;
            RADIO->TASKS_RSSISTART = 1;
            while (!RADIO->EVENTS_RSSIEND) {}
            int r = -(int)RADIO->RSSISAMPLE;
            if (r > best) best = r;
            sum += r;
            n++;
        }
        s->level[ch - 11] = (int8_t)best;
        s->mean[ch - 11] = (int8_t)(n ? sum / n : -127);
    }
    disable();
    set_channel(keep);
}

static int send(const volatile uint8_t *d) {
    uint8_t n = d[0];
    if (n < 1 || n > 125) return -1;
    disable();
    buf[0] = n + 2;                     // the radio adds the FCS
    for (int i = 0; i < n; i++) buf[1 + i] = d[1 + i];
    RADIO->PACKETPTR = (uint32_t)buf;
    RADIO->EVENTS_END = 0;
    RADIO->SHORTS = RADIO_SHORTS_TXREADY_START_Msk | RADIO_SHORTS_END_DISABLE_Msk;
    RADIO->EVENTS_DISABLED = 0;
    RADIO->TASKS_TXEN = 1;
    while (!RADIO->EVENTS_DISABLED) {}
    NETCORE->sent++;
    return 0;
}

static int temp_quarters(void) {
    THERMO->EVENTS_DATARDY = 0;
    THERMO->TASKS_START = 1;
    while (!THERMO->EVENTS_DATARDY) {}
    THERMO->EVENTS_DATARDY = 0;
    int t = (int32_t)THERMO->TEMP;
    THERMO->TASKS_STOP = 1;
    return t;
}

// The steps the radio has: 0 down to -8 dBm by one, then -12, -16, -20 and -40
static bool power_ok(int dbm) { return (dbm <= 0 && dbm >= -8) || dbm == -12 || dbm == -16 || dbm == -20 || dbm == -40; }

static int command(uint32_t cmd, int32_t arg, const volatile uint8_t *data) {
    switch (cmd) {
    case NETCORE_CHANNEL:
        if (arg < 11 || arg > 26) return -1;
        set_channel((uint8_t)arg);
        break;
    case NETCORE_LISTEN:
        listening = arg != 0;
        if (!listening) disable();
        break;
    case NETCORE_SCAN:
        if (arg < 1 || arg > 1000) return -1;
        scan(arg);
        break;
    case NETCORE_TEMP:
        return temp_quarters();
    case NETCORE_SEND:
        if (send(data) < 0) return -1;
        break;
    case NETCORE_POWER:
        if (!power_ok(arg)) return -1;
        RADIO->TXPOWER = (uint32_t)arg & 0xFF;      // the register takes dBm as a signed byte at its steps
        break;
    default:
        return -1;
    }
    if (listening) rx_start();          // a command leaves the radio as it found it: receiving if it was
    return 0;
}

int main(void) {
    netcore_shm_t *s = NETCORE;
    radio_init();
    s->version = NETCORE_VERSION;
    uint32_t seen = s->cmd_seq;
    __DMB();
    s->magic = NETCORE_MAGIC;
    for (;;) {
        if (s->cmd_seq != seen) {
            seen = s->cmd_seq;
            __DMB();
            s->result = command(s->cmd, s->arg, s->data);
            __DMB();
            s->done_seq = seen;
        }
        if (listening) rx_poll();
    }
}
