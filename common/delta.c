// SPDX-License-Identifier: Apache-2.0
#include "delta.h"

enum { LITERALS, LITERAL, LENGTH, FROM, RIGHT, COPY, WRONG, CORRECTION };

int craft_delta_take(craft_delta_t *d, const uint8_t *in, size_t n, uint32_t room) {
    uint8_t b[64];
    size_t k = 0;
    if (d->held && n) { d->held = false; k = 1; }       // the number of the copy that goes on
    while (d->out < d->size) {
        if (d->state == COPY) {
            // The number that started this copy counts as taken only when the copy is done: it is given again until then
            while (d->run) {
                if (!room) { d->held = true; return (int)k - 1; }
                uint32_t c = d->run < sizeof b ? d->run : sizeof b;
                if (c > room) c = room;
                if (!d->read(d->from, b, c) || !d->write(b, c)) return -1;
                d->from += c; d->out += c; d->run -= c; d->left -= c; room -= c;
            }
            d->state = d->left ? WRONG : LITERALS;
            continue;
        }
        if (k == n || !room) return (int)k;
        const uint8_t v = in[k++];
        if (d->state == LITERAL || d->state == CORRECTION) {
            if (!d->write(&v, 1)) return -1;
            d->out++; room--;
            if (d->state == CORRECTION) { d->from++; d->left--; }
            if (!--d->run) d->state = d->state == LITERAL ? LENGTH : d->left ? RIGHT : LITERALS;
            continue;
        }
        if (d->shift > 28 || (d->shift == 28 && v > 15)) return -1;
        d->number |= (uint32_t)(v & 127) << d->shift;
        d->shift += 7;
        if (v & 128) continue;
        const uint32_t x = d->number;
        d->number = d->shift = 0;
        switch (d->state) {
        case LITERALS:
            if (x > d->size - d->out) return -1;
            d->run = x; d->from += x;
            d->state = x ? LITERAL : LENGTH;
            break;
        case LENGTH:
            if (!x || x > d->size - d->out) return -1;
            d->left = x;
            d->state = FROM;
            break;
        case FROM:
            d->from += x >> 1 ^ -(x & 1);
            if (d->from > d->old_size || d->left > d->old_size - d->from) return -1;
            d->state = RIGHT;
            break;
        case RIGHT:
            if (x > d->left) return -1;
            d->run = x;
            d->state = COPY;
            break;
        case WRONG:
            if (!x || x > d->left) return -1;
            d->run = x;
            d->state = CORRECTION;
            break;
        }
    }
    return (int)k;
}
