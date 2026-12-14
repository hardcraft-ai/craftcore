// SPDX-License-Identifier: Apache-2.0
// The nRF52's radio as an nRF24L01+ talks: Enhanced ShockBurst (a packet control field with the payload's length, a
// packet id and a no-acknowledge flag; acknowledgements and retries), or the older fixed-length ShockBurst without
// that field. A board with this driver exchanges packets with nRF24L01+ modules and with other nRF52s, on the same
// channel, rate, address and CRC.
//
// Addresses are given as an nRF24L01+'s address registers take them: the least significant byte first, so
// "e7e7e7e7e7" and an nRF24's TX_ADDR written with those bytes are the same address. The byte given last goes on air
// first.
//
// Not with Bluetooth: the SoftDevice owns the radio, so this is built only when CRAFT_BLE is off.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define ESB_MAX_PAYLOAD 32

typedef struct {
    uint8_t channel;        // 0..125: 2400 + channel MHz
    uint16_t rate_k;        // 250, 1000 or 2000 kbit/s
    uint8_t addr_len;       // 3..5 bytes
    uint8_t crc;            // 1 or 2 bytes
    bool dynamic;           // Enhanced ShockBurst: length in the packet; false: fixed length, no acknowledgements
    uint8_t fixed_len;      // the payload's length when not dynamic, 1..32
    bool ack;               // ask for acknowledgements when sending, and give them when receiving (dynamic only)
    uint8_t retries;        // 0..15 more tries when no acknowledgement comes
    uint16_t retry_us;      // how long to wait for an acknowledgement, 250..4000 µs
    int8_t power_dbm;       // 4, 3, 0, -4, -8, -12, -16, -20 or -40
    bool datasheet_noack;   // the no-acknowledge bit as the nRF24L01+'s data sheet has it (1: no acknowledgement), as
                            // some copies of the chip send and read it; the nRF24L01+ itself does the opposite
    uint8_t rx_addr[5];     // the address to listen on
} esb_config_t;

typedef struct {
    uint8_t len;
    uint8_t data[ESB_MAX_PAYLOAD];
    int8_t rssi;            // dBm
    uint8_t pid;            // the packet id (dynamic only)
    bool noack;             // the sender asked for no acknowledgement
} esb_packet_t;

// An nRF24L01+'s own defaults: channel 2, 2 Mbit/s, e7e7e7e7e7, CRC 2 bytes; here with dynamic length, the
// acknowledgements on, 3 retries after 500 µs and 0 dBm.
void esb_defaults(esb_config_t *c);
// Take a configuration; false if a value is out of range (nothing changes then). Listening goes on with it.
bool esb_configure(const esb_config_t *c);
const esb_config_t *esb_config(void);

// Send one packet to `addr` (addr_len bytes). With the acknowledgements on and `ack`: the number of tries it took
// (1..retries+1), or -1 when none was acknowledged. Without: 0 once sent. Takes at most (retries+1) * (retry_us +
// the packet's time); listening stops for that long and goes on after.
int esb_send(const uint8_t *addr, const void *data, uint8_t len, bool ack);

// Listen on the configured address, or stop. Packets wait in a small queue for esb_receive().
void esb_listen(bool on);
bool esb_listening(void);
// The next packet received, if any.
bool esb_receive(esb_packet_t *p);

// The bare carrier on the channel for `ms` milliseconds, at the set power: for a test with a receiver's signal meter.
void esb_carrier(uint32_t ms);

typedef struct { uint32_t sent, acked, failed, received, dropped, bad_crc; } esb_counts_t;
const esb_counts_t *esb_counts(void);

// "++radio ...": the line protocol's command; the packets heard while listening go out as "rx ..." lines on the
// link that started it. esb_poll() sends them: call it from the main loop (craft_poll does).
void esb_command(const char *args);
void esb_poll(void);
