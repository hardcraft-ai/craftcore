// SPDX-License-Identifier: Apache-2.0
// ++radio for an IEEE 802.15.4 radio at 2.4 GHz, the PHY under Thread and Zigbee: the command, and received frames as
// lines that say what their MAC header does (ieee154.c). The platform gives the radio itself, the hw functions below.
#pragma once
#include <stdbool.h>
#include <stdint.h>

extern const char ieee154_hw_error[];           // what to say when the radio does not answer
bool ieee154_hw_ready(void);                    // starts the radio when it is not on yet; false: it does not answer
bool ieee154_hw_channel(int channel);           // 11..26; a radio that listens goes on listening, on the new channel
bool ieee154_hw_listen(bool on);
bool ieee154_hw_energy(int channel, int ms, int *strongest, int *mean);     // dBm; keeps the watchdog fed
extern const char *ieee154_hw_no_scan;              // a platform without an energy scan yet says why here (else NULL)
bool ieee154_hw_power(int dbm);                 // false: not a power this radio has
extern const char ieee154_hw_powers[];          // the powers it has, in words
bool ieee154_hw_send(const uint8_t *frame, int len);                        // without its FCS, which the radio adds
uint32_t ieee154_hw_dropped(void);              // frames lost for want of room

// The platform calls these: one for "++radio ARGS", one for each received frame (f without its FCS, n bytes)
void ieee154_command(const char *args);
void ieee154_frame(int channel, int dbm, bool crc_ok, const uint8_t *f, int n);

// What a frame's MAC header says, written at o; returns the end. At most IEEE154_DESCRIBE characters, no NUL.
#define IEEE154_DESCRIBE 128
char *ieee154_describe(char *o, const uint8_t *f, int n);
