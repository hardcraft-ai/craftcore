// SPDX-License-Identifier: Apache-2.0
// The STM32WBA's radio in IEEE 802.15.4 mode, for ++radio (common/ieee154.c).
//
// The radio's registers are not documented; ST gives a library for it, its link layer, as a compiled file under ST's
// licence, which the build fetches with the few ST sources it needs (craftcore.cmake). Beneath this file is ll_glue.c.
// The library's raw 802.15.4 interface (ST's "RAL") reports received frames from its own interrupts; they are copied
// there into a ring, which craft_poll() empties, and craft_poll() runs the library's background work too. The radio
// starts at the first ++radio: it needs the 32 MHz crystal and the 32 kHz one.
#include <stdbool.h>
#include <string.h>

#include "craft.h"
#include "ieee154.h"
#include "radio154.h"
#include "stm32wba.h"

#include "ll_fw_config.h"                 // what st_802154_ral.h takes for granted: the library's build options
#include "common_types.h"
#include "st_802154_ral.h"
#include "st_802154_ral_callbacks.h"

bool ll_glue_clocks(void);
void ll_glue_poll(void);
void ll_sys_thread_init(void);

const char ieee154_hw_error[] = "error: the radio does not answer\n";

static bool running, listening, measuring;
static uint8_t channel = 15;
static int8_t power;
static volatile uint32_t dropped;
static volatile bool tx_done;
static volatile st_802154_ral_error_t tx_error;

// ---- received frames, from the library's interrupt to craft_poll()

#define ENTRIES 32
static struct { uint8_t channel, len; int8_t dbm; bool crc_ok; uint8_t frame[127]; } ring[ENTRIES];
static volatile uint32_t head, tail;

static void on_rx(uint8_t *f, st_802154_ral_receive_done_metadata_t *about) {
    // The length counts the two bytes of the FCS, which the radio has checked and which are not passed on
    if (!listening || measuring || (about->error != ST_802154_RAL_ERROR_NONE && about->error != ST_802154_RAL_ERROR_FCS))
        return;
    if (about->length < 2 || about->length > 127) return;
    if (head - tail == ENTRIES) { dropped++; return; }
    uint32_t i = head % ENTRIES;
    ring[i].channel = channel;
    ring[i].dbm = about->power;
    ring[i].crc_ok = about->error == ST_802154_RAL_ERROR_NONE;
    ring[i].len = (uint8_t)(about->length - 2);
    memcpy(ring[i].frame, f, ring[i].len);
    __DMB();
    head++;
}

static void on_tx(uint8_t *f, st_802154_ral_error_t error, const st_802154_ral_transmit_done_metadata_t *about) {
    (void)f;
    (void)about;
    tx_error = error;
    tx_done = true;
}

// The library's energy detection gives, despite its name for it, an IEEE 802.15.4 ED level: 0..255 in 40 steps of
// 1 dB (6, 12, 19 ... 249, 255). Against the RSSI of received frames, level 0 is about -100 dBm, so 255 is -60 dBm
// and more (NOTES.md).
#define ED_FLOOR_DBM (-100)
static volatile bool ed_done;
static volatile uint8_t ed_level;
static void on_ed(int8_t level) { ed_level = (uint8_t)level; ed_done = true; }
static int ed_dbm(unsigned level) { return ED_FLOOR_DBM + (int)((level * 40 + 127) / 255); }

static void on_cca(uint8_t error) { (void)error; }
static void on_ack_started(bool fpb, bool seb) { (void)fpb; (void)seb; }
static void on_tx_started(uint64_t t) { (void)t; }

uint32_t ieee154_hw_dropped(void) { return dropped; }

// ---- transmit power: whole dBm from -20 to 10, ST's table for the chip turns them into the amplifier's settings

const char ieee154_hw_powers[] = "-20 to 10";

bool ieee154_hw_power(int dbm) {
    if (dbm < -20 || dbm > 10) return false;
    if (st_802154_ral_tx_power_set((int8_t)dbm) != ST_802154_RAL_ERROR_NONE) return false;
    power = (int8_t)dbm;
    return true;
}

// ---- the radio's start

static bool radio_on(void) {
    static struct st_802154_ral_cbk_dispatch_tbl calls = {
        .st_802154_ral_cbk_ed_scan_done = on_ed,
        .st_802154_ral_cbk_tx_done = on_tx,
        .st_802154_ral_cbk_rx_done = on_rx,
        .st_802154_ral_cbk_cca_done = on_cca,
        .st_802154_ral_cbk_tx_ack_started = on_ack_started,
        .st_802154_ral_cbk_tx_started = on_tx_started,
    };
    if (!ll_glue_clocks()) return false;
    st_802154_ral_init();               // first: it sets up the library's timers and memory, which the rest takes
    ll_sys_thread_init();
    st_802154_ral_call_back_funcs_init(&calls);
    ll_glue_poll();
    // Every frame, to anyone, of any kind: no address filter, and no acknowledgements from us
    st_802154_ral_promiscuous_set(true);
    st_802154_ral_set_continuous_reception(true);
    st_802154_ral_set_max_frame_retries(0);
    st_802154_ral_set_csma_en(0);
    st_802154_ral_set_cca_en(0);
    if (st_802154_ral_tx_power_set(0) != ST_802154_RAL_ERROR_NONE) return false;
    power = 0;
    return running = true;
}

bool ieee154_hw_ready(void) {
    static bool tried;                  // the library starts once
    if (running) return true;
    if (tried) return false;
    tried = true;
    return radio_on();
}

// ---- receiving and the rest

static bool receive(void) { return st_802154_ral_receive(channel) == ST_802154_RAL_ERROR_NONE; }
static void idle(void) { st_802154_ral_sleep(); }

bool ieee154_hw_channel(int ch) {
    channel = (uint8_t)ch;
    st_802154_ral_set_channel(channel);
    return listening ? receive() : true;
}

bool ieee154_hw_listen(bool on) {
    if (on == listening) return true;
    if (!on) idle();
    listening = on;
    return on ? receive() : true;
}

// One detection a 2 ms piece of the time asked: the strongest of them, and their mean in dBm.
bool ieee154_hw_energy(int ch, int ms, int *strongest, int *mean) {
    int max = -128, sum = 0, n = 0;
    measuring = true;
    for (uint32_t t = craft_ms(); n == 0 || craft_ms() - t < (uint32_t)ms;) {
        const st_802154_ral_scan_ed_metadata_t about = { .channel = (uint8_t)ch };
        uint16_t piece = ms < 2 ? (uint16_t)ms : 2;
        ed_done = false;
        if (st_802154_ral_energy_detection(piece, &about) != ST_802154_RAL_ERROR_NONE) break;
        for (uint32_t t0 = craft_ms(); !ed_done && craft_ms() - t0 < piece + 100u;) { craft_watchdog(); ll_glue_poll(); }
        if (!ed_done) break;
        int dbm = ed_dbm(ed_level);
        if (dbm > max) max = dbm;
        sum += dbm;
        n++;
    }
    measuring = false;
    *strongest = max;
    *mean = n ? sum / n : -128;
    if (listening) return receive() && n > 0;
    idle();
    return n > 0;
}

bool ieee154_hw_send(const uint8_t *frame, int len) {
    static uint8_t psdu[127];
    if (len < 1 || len > 125) return false;
    memcpy(psdu, frame, (size_t)len);
    const st_802154_ral_transmit_metadata_t about = {
        .tx_power = power,
        .tx_channel = channel,
        .rx_channel_after_tx_done = channel,
    };
    tx_done = false;
    // The length on air counts the FCS, which the radio adds
    if (st_802154_ral_transmit(psdu, (uint8_t)(len + 2), &about) != ST_802154_RAL_ERROR_NONE) return false;
    for (uint32_t t = craft_ms(); !tx_done;) {
        ll_glue_poll();
        if (craft_ms() - t > 50) return false;
    }
    if (listening) receive(); else idle();
    // A frame that asked for an acknowledgement and got none has still been sent
    return tx_error == ST_802154_RAL_ERROR_NONE || tx_error == ST_802154_RAL_ERROR_NO_ACK;
}

void radio154_poll(void) {
    if (!running) return;
    ll_glue_poll();
    while (tail != head) {
        uint32_t i = tail % ENTRIES;
        __DMB();
        if (listening) ieee154_frame(ring[i].channel, ring[i].dbm, ring[i].crc_ok, ring[i].frame, ring[i].len);
        __DMB();
        tail++;
    }
}
