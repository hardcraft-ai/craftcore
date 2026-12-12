// SPDX-License-Identifier: Apache-2.0
// probe-pico: a CMSIS-DAP v2 probe. Each USB packet from the host is one command; the reply goes back in one packet.
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/watchdog.h"
#include "tusb.h"
#include "dap.h"

// Commands as they arrive (the host may queue DAP_PACKET_COUNT of them)
static uint8_t queue[DAP_PACKET_COUNT][DAP_PACKET_SIZE];
static volatile uint32_t head, tail;

void tud_vendor_rx_cb(uint8_t itf, uint8_t const *buffer, uint16_t n) {
    if (head - tail < DAP_PACKET_COUNT) {
        uint8_t *q = queue[head % DAP_PACKET_COUNT];
        memset(q, 0, DAP_PACKET_SIZE);
        memcpy(q, buffer, n > DAP_PACKET_SIZE ? DAP_PACKET_SIZE : n);
        head++;
    }
    // The copy in the class's own buffer is not used
    uint8_t drop[64];
    while (tud_vendor_n_available(itf)) tud_vendor_n_read(itf, drop, sizeof drop);
}

int main(void) {
    dap_init();
    tusb_init();
    watchdog_enable(1000, true);
    static uint8_t res[DAP_PACKET_SIZE];
    for (;;) {
        watchdog_update();
        tud_task();
        // One reply at a time in the send buffer: replies queued together would go out as one transfer, and the
        // host would no longer see where each one ends
        if (head != tail && tud_vendor_write_available() == CFG_TUD_VENDOR_TX_BUFSIZE) {
            uint32_t n = dap_command(queue[tail % DAP_PACKET_COUNT], res);
            tail++;
            if (n) { tud_vendor_write(res, n); tud_vendor_write_flush(); }
        }
    }
}
