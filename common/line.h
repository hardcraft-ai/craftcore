// SPDX-License-Identifier: Apache-2.0
// One input stream of the line protocol. Lines end in CR or LF; ESC (27) makes the next character literal.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "craft.h"

typedef void (*craft_sink_t)(const void *data, size_t n);

typedef struct {
    char line[512];
    size_t len;
    bool escape;
    craft_sink_t sink;      // where replies to this stream go
    bool trusted;           // may change the adapter itself: USB, and Bluetooth (the GATT service asks for an encrypted link)
} craft_input_t;

void craft_feed(craft_input_t *in, int c);
// The device craft_init() was given: the platform's craft_init() hands it on
void craft_set_device(const craft_device_t *device);
