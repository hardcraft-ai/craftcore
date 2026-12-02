// SPDX-License-Identifier: Apache-2.0
// Identity of this adapter: a name that is unique on the network and the board's serial number.
#pragma once
#include <stddef.h>

// "<name>-xxxxxx", e.g. "buscraft-1a2b3c": six hex digits hashed from the board's unique id. Host name and mDNS name.
const char *id_name(void);
// "<Title>-xxxxxx", the same digits: the Bluetooth name.
const char *id_ble_name(void);
// The board's unique id as 16 hex digits, the same string as the USB serial number.
const char *id_serial(void);
// The reply to ++id and to a discovery query: "<name>-xxxxxx, serial <16 hex>, fw-pico <version>\n". Returns its length.
int id_line(char *buf, size_t n);
