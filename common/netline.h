// SPDX-License-Identifier: Apache-2.0
// The line protocol on a network, over lwIP run from the main loop: a TCP socket (port 5025), the same port answering
// an "++id" datagram, and the name NAME.local by mDNS. The platform brings the interface up and calls these.
#pragma once
#include <stdbool.h>

#include "lwip/netif.h"

#define NETLINE_PORT 5025

// `work` moves the network on (received frames, lwIP's timers) while a long reply waits for room
void netline_start(struct netif *netif, void (*work)(void));
void netline_poll(void);                // from the main loop: the lines received, the replies out
bool netline_client(void);              // somebody has the TCP socket open
