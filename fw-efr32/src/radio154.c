// SPDX-License-Identifier: Apache-2.0
// The SiMG301's radio in IEEE 802.15.4 mode, for ++radio (common/ieee154.c).
//
// The radio's registers are not documented; Silicon Labs gives a library for it, RAIL, as a compiled file under the
// Zlib licence, which the build fetches (craftcore.cmake). Beneath it is rail_glue.c. The library runs the radio from
// interrupts of its own; received frames are copied there into a ring, which craft_poll() empties. The radio starts
// at the first ++radio, since it needs the 38.4 MHz crystal.
#include <stdbool.h>
#include <string.h>

#include "craft.h"
#include "efr32.h"
#include "ieee154.h"
#include "radio154.h"
#include "rail_glue.h"

#include "sl_rail.h"
#include "sl_rail_ieee802154.h"

const char ieee154_hw_error[] = "error: the radio does not answer\n";

static sl_rail_handle_t rail;
static bool running, listening, measuring;
static uint8_t channel = 15;
static volatile uint32_t dropped;
static volatile bool calibrate;
static volatile sl_rail_events_t tx_result;

// ---- received frames, from the library's interrupt to craft_poll()

#define ENTRIES 32
static struct { uint8_t channel, len; int8_t dbm; bool crc_ok; uint8_t frame[127]; } ring[ENTRIES];
static volatile uint32_t head, tail;

static void take_frame(sl_rail_handle_t h) {
    sl_rail_rx_packet_info_t info;
    sl_rail_rx_packet_details_t about;
    uint8_t raw[128];                   // the length, then the frame; the FCS stays in the radio
    sl_rail_rx_packet_handle_t p = sl_rail_get_rx_packet_info(h, SL_RAIL_RX_PACKET_HANDLE_NEWEST, &info);
    if (p == SL_RAIL_RX_PACKET_HANDLE_INVALID || info.packet_bytes < 1 || info.packet_bytes > sizeof raw) return;
    if (sl_rail_get_rx_packet_details(h, p, &about) != SL_RAIL_STATUS_NO_ERROR) return;
    if (head - tail == ENTRIES) { dropped++; return; }
    sl_rail_copy_rx_packet(h, raw, &info);
    uint32_t i = head % ENTRIES;
    ring[i].channel = (uint8_t)about.channel;
    ring[i].dbm = about.rssi_dbm;
    ring[i].crc_ok = about.crc_passed;
    ring[i].len = (uint8_t)(info.packet_bytes - 1);
    memcpy(ring[i].frame, raw + 1, info.packet_bytes - 1u);
    __DMB();
    head++;
}

static void on_event(sl_rail_handle_t h, sl_rail_events_t events) {
    if (events & SL_RAIL_EVENT_RX_PACKET_RECEIVED && listening && !measuring) take_frame(h);
    if (events & SL_RAIL_EVENT_RX_FIFO_OVERFLOW) dropped++;
    if (events & SL_RAIL_EVENTS_TX_COMPLETION) tx_result = events & SL_RAIL_EVENTS_TX_COMPLETION;
    if (events & SL_RAIL_EVENT_CAL_NEEDED) calibrate = true;
}

uint32_t ieee154_hw_dropped(void) { return dropped; }

// ---- transmit power: the amplifier's settings Silicon Labs gives for the 10 dBm part

static const struct { int8_t dbm; uint8_t setting; } powers[] = {
    { -14, 1 }, { -8, 2 }, { -5, 3 }, { -2, 4 }, { 0, 5 }, { 1, 6 }, { 2, 7 }, { 3, 8 }, { 4, 9 }, { 5, 11 },
    { 6, 13 }, { 7, 16 }, { 8, 19 }, { 9, 25 }, { 10, 34 },
};
#define POWERS (sizeof powers / sizeof powers[0])
const char ieee154_hw_powers[] = "-14, -8, -5, -2, or 0 to 10";

// The library asks here for the setting of a power in tenths of a dBm: the strongest one not above it. It has an older
// and a newer way to ask; the newer one (sli_rail_3_pa) is unfinished in this release: it asks, and leaves the
// amplifier as it was.
const bool sli_rail_3_pa = false;
RAIL_Status_t RAIL_ConvertDbmToPowerSettingEntry(RAIL_Handle_t h, RAIL_TxPowerMode_t mode, RAIL_TxPower_t ddbm,
                                                 RAIL_TxPowerSettingEntry_t *to) {
    (void)h;
    (void)mode;
    unsigned i = POWERS - 1;
    while (i && powers[i].dbm * 10 > ddbm) i--;
    to->paPowerSetting = powers[i].setting;
    to->minPaPowerDdbm = powers[0].dbm * 10;
    to->maxPaPowerDdbm = powers[POWERS - 1].dbm * 10;
    to->currentPaPowerDdbm = powers[i].dbm * 10;
    return RAIL_STATUS_NO_ERROR;
}
sl_rail_status_t sl_railcb_convert_ddbm_to_power_setting_entry(sl_rail_handle_t h, sl_rail_tx_power_t ddbm,
        sl_rail_tx_pa_mode_t mode, sl_rail_tx_power_t most, sl_rail_tx_power_setting_entry_t *to) {
    (void)h; (void)ddbm; (void)mode; (void)most; (void)to;
    return SL_RAIL_STATUS_INVALID_CALL;
}
// Raw levels are another chip's way
RAIL_TxPowerLevel_t RAIL_ConvertDbmToRaw(RAIL_Handle_t h, RAIL_TxPowerMode_t mode, RAIL_TxPower_t ddbm) {
    (void)h; (void)mode; (void)ddbm;
    return SL_RAIL_TX_POWER_LEVEL_INVALID;
}
RAIL_TxPower_t RAIL_ConvertRawToDbm(RAIL_Handle_t h, RAIL_TxPowerMode_t mode, RAIL_TxPowerLevel_t raw) {
    (void)h; (void)mode; (void)raw;
    return SL_RAIL_TX_POWER_MIN;
}

bool ieee154_hw_power(int dbm) {
    for (unsigned i = 0; i < POWERS; i++)
        if (powers[i].dbm == dbm) return sl_rail_set_tx_power_dbm(rail, (sl_rail_tx_power_t)(dbm * 10)) == SL_RAIL_STATUS_NO_ERROR;
    return false;
}

// ---- the radio's start

#define CRYSTAL_CTUNE 173               // the load capacitors for the Explorer Kit's crystal

static bool radio_on(void) {
    static sl_rail_fifo_buffer_align_t tx_fifo[128 / sizeof(sl_rail_fifo_buffer_align_t)];
    if (!rail_glue_crystal(CRYSTAL_CTUNE)) return false;
    sl_rail_config_t config = {
        .events_callback = on_event,
        .rx_packet_queue_entries = sl_rail_builtin_rx_packet_queue_entries,
        .p_rx_packet_queue = sl_rail_builtin_rx_packet_queue_ptr,
        .rx_fifo_bytes = sl_rail_builtin_rx_fifo_bytes,
        .p_rx_fifo_buffer = sl_rail_builtin_rx_fifo_ptr,
        .tx_fifo_bytes = sizeof tx_fifo,
        .p_tx_fifo_buffer = tx_fifo,
    };
    const sl_rail_tx_power_config_t amplifier = {
        .mode = SL_RAIL_TX_POWER_MODE_2P4_GHZ_HIGHEST, .voltage_mv = 3300, .ramp_time_us = 2,
    };
    const sl_rail_state_transitions_t receive = { .success = SL_RAIL_RF_STATE_RX, .error = SL_RAIL_RF_STATE_RX };
    rail = SL_RAIL_EFR32_HANDLE;
#define DO(call) if ((call) != SL_RAIL_STATUS_NO_ERROR) return false
    DO(sl_rail_copy_device_info(rail));
    DO(sl_rail_init(&rail, &config, NULL));
    DO(sl_rail_config_cal(rail, SL_RAIL_CAL_ALL));
    DO(sl_rail_ieee802154_config_2p4_ghz_radio(rail));
    DO(sl_rail_config_tx_power(rail, &amplifier));
    DO(sl_rail_set_tx_power_dbm(rail, 0));
    // Every frame, to anyone, of any kind, also a damaged one: the library's own 802.15.4 filter is not switched on
    DO(sl_rail_config_rx_options(rail, SL_RAIL_RX_OPTIONS_ALL, SL_RAIL_RX_OPTION_IGNORE_CRC_ERRORS));
    DO(sl_rail_set_rx_transitions(rail, &receive));
    DO(sl_rail_config_events(rail, SL_RAIL_EVENTS_ALL, SL_RAIL_EVENT_RX_PACKET_RECEIVED | SL_RAIL_EVENT_RX_FIFO_OVERFLOW
                             | SL_RAIL_EVENTS_TX_COMPLETION | SL_RAIL_EVENT_CAL_NEEDED));
#undef DO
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

static bool receive(void) { return sl_rail_start_rx(rail, channel, NULL) == SL_RAIL_STATUS_NO_ERROR; }
static void idle(void) { sl_rail_idle(rail, SL_RAIL_IDLE_ABORT, true); }

bool ieee154_hw_channel(int ch) {
    channel = (uint8_t)ch;
    return listening ? receive() : true;
}

bool ieee154_hw_listen(bool on) {
    if (on == listening) return true;
    if (!on) idle();
    listening = on;
    return on ? receive() : true;
}

bool ieee154_hw_energy(int ch, int ms, int *strongest, int *mean) {
    int max = -128 * 4, sum = 0, n = 0;
    measuring = true;
    bool ok = sl_rail_start_rx(rail, (uint16_t)ch, NULL) == SL_RAIL_STATUS_NO_ERROR;
    for (uint32_t t = craft_ms(); ok && craft_ms() - t <= (uint32_t)ms;) {
        craft_watchdog();
        int16_t q = sl_rail_get_rssi(rail, SL_RAIL_GET_RSSI_NO_WAIT);      // in quarters of a dBm
        if (q != SL_RAIL_RSSI_INVALID) {
            if (q > max) max = q;
            sum += q;
            n++;
        }
        for (volatile int i = 0; i < 200; i++) {}
    }
    idle();
    measuring = false;
    *strongest = max / 4;
    *mean = n ? sum / n / 4 : -128;
    return (listening ? receive() : true) && ok;
}

bool ieee154_hw_send(const uint8_t *frame, int len) {
    uint8_t phr = (uint8_t)(len + 2);   // the length on air counts the FCS, which the radio adds
    const sl_rail_state_transitions_t after = {
        .success = listening ? SL_RAIL_RF_STATE_RX : SL_RAIL_RF_STATE_IDLE,
        .error = listening ? SL_RAIL_RF_STATE_RX : SL_RAIL_RF_STATE_IDLE,
    };
    if (sl_rail_set_tx_transitions(rail, &after) != SL_RAIL_STATUS_NO_ERROR) return false;
    sl_rail_write_tx_fifo(rail, &phr, 1, true);
    if (sl_rail_write_tx_fifo(rail, frame, (uint16_t)len, false) != len) return false;
    tx_result = 0;
    if (sl_rail_start_tx(rail, channel, SL_RAIL_TX_OPTIONS_DEFAULT, NULL) != SL_RAIL_STATUS_NO_ERROR) return false;
    for (uint32_t t = craft_ms(); !tx_result;) if (craft_ms() - t > 50) { idle(); if (listening) receive(); return false; }
    return tx_result & SL_RAIL_EVENT_TX_PACKET_SENT;
}

void radio154_poll(void) {
    if (!running) return;
    while (tail != head) {
        uint32_t i = tail % ENTRIES;
        __DMB();
        if (listening) ieee154_frame(ring[i].channel, ring[i].dbm, ring[i].crc_ok, ring[i].frame, ring[i].len);
        __DMB();
        tail++;
    }
    if (calibrate) {                    // the temperature has moved: the library says so, the main loop does it
        calibrate = false;
        sl_rail_calibrate(rail, NULL, SL_RAIL_CAL_ALL_PENDING);
    }
}
