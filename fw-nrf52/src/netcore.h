// SPDX-License-Identifier: Apache-2.0
// What the two cores of an nRF5340 share: one block of the application core's RAM, which the application core opens
// to the network core (the SPU), with commands one way and received IEEE 802.15.4 frames the other. The application
// core writes a command and its number; the network core carries it out and writes the number back as done. Frames
// go into a ring the network core fills and the application core empties.
#pragma once
#include <stdint.h>

#define NETCORE_SHM 0x2007C000u         // the 8 kB RAM region 62 of the application core
#define NETCORE_SHM_REGION 62
#define NETCORE_MAGIC 0x34353124u       // written by the network core once it runs
#define NETCORE_VERSION 1
#define NETCORE_RING 24

enum {
    NETCORE_IDLE = 0,
    NETCORE_CHANNEL,                    // arg: channel 11..26
    NETCORE_LISTEN,                     // arg: 1 receive, 0 stop
    NETCORE_SCAN,                       // arg: milliseconds on each channel; result in level[]
    NETCORE_TEMP,                       // result: the chip's temperature in quarter degrees
    NETCORE_SEND,                       // data[0]: length of the frame without its FCS, data[1..]: the frame
    NETCORE_POWER,                      // arg: transmit power in dBm
};

typedef struct {
    uint8_t phr;                        // the PHY header: length of the frame with its two-byte FCS
    uint8_t psdu[127];
    int8_t rssi;                        // dBm
    uint8_t channel;
    uint8_t crc_ok;
    uint8_t pad;
    uint32_t us;                        // the network core's microsecond clock at the end of the frame
} netcore_frame_t;

typedef struct {
    volatile uint32_t magic, version;
    volatile uint32_t cmd_seq, cmd;     // from the application core
    volatile int32_t arg;
    volatile uint8_t data[128];
    volatile uint32_t done_seq;         // from the network core
    volatile int32_t result;
    volatile int8_t level[16];          // the scan: strongest RSSI on channels 11..26, dBm
    volatile int8_t mean[16];           // and its mean
    volatile uint32_t received, bad_crc, dropped, sent;
    volatile uint32_t head;             // the network core's next slot
    volatile uint32_t tail;             // the application core's next slot to read
    netcore_frame_t ring[NETCORE_RING];
} netcore_shm_t;

_Static_assert(sizeof(netcore_shm_t) <= 8192, "the shared block is one 8 kB RAM region");

#define NETCORE ((netcore_shm_t *)NETCORE_SHM)
