// SPDX-License-Identifier: Apache-2.0
#include "engine.h"

#include "craft.h"
#include "efr32.h"

#define LAST    ((void *)1)
#define ALIGNED (1u << 29)

bool engine_do(const engine_t *c) {
    // One descriptor of the engine's own memory transfer, for what goes in or comes out
    struct { void *data; void *next; uint32_t length; } what = { c->in ? (void *)(uintptr_t)c->in : c->out, LAST, c->bytes | ALIGNED };
    SEMAILBOX_HOST_TypeDef *box = SEMAILBOX_HOST;
    CMU->CLKEN1_SET = CMU_CLKEN1_SEMAILBOXHOST;
    __DSB();
    box->TX_HEADER = 4 * (5 + c->count);
    const uint32_t message[] = { 0, c->command, c->in ? (uint32_t)&what : 0, c->out ? (uint32_t)&what : 0, c->params[0], c->params[1] };
    for (unsigned i = 0; i < 4 + c->count; i++) box->FIFO = message[i];
    const uint32_t t = craft_ms();
    while (!(box->RX_STATUS & SEMAILBOX_RX_STATUS_RXINT)) {
        craft_watchdog();
        if (craft_ms() - t > c->ms) return false;
    }
    const uint32_t answer = box->RX_HEADER;
    (void)box->FIFO;
    __DSB();
    return !((answer >> 16) & 15);
}
