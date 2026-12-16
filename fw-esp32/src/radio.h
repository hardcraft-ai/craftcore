// SPDX-License-Identifier: Apache-2.0
// Wi-Fi (net.c) and Bluetooth LE (ble.c): the line protocol on both. The main task polls them.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define NET_PORT 5025

void net_init(void);                                    // joins the stored network, if there is one
void net_poll(void);
bool net_set_wifi(const char *ssid, const char *pass);  // stores and joins; an empty name forgets the network
void net_status(char *buf, size_t n);                   // one text line
void ble_init(void);
void ble_poll(void);
