// SPDX-License-Identifier: Apache-2.0
// A UART as the link of the line protocol, for an nRF52 without USB (the nRF52832 of Nordic's nRF52 DK): UART0 at
// 115200 baud, 8N1, no flow control. On the DK its pins go to the serial port of the board's own J-Link, which the
// computer sees as a USB serial port. Received bytes go into a ring from the UART's interrupt, so a long reply sent
// meanwhile loses none.
#include "nrf52.h"

#define RING 256
static volatile uint8_t ring[RING];
static volatile uint32_t head, tail;

void UARTE0_UART0_IRQHandler(void) {
    while (NRF_UART0->EVENTS_RXDRDY) {
        NRF_UART0->EVENTS_RXDRDY = 0;
        uint8_t c = (uint8_t)NRF_UART0->RXD;
        if (head - tail < RING) ring[head++ % RING] = c;
    }
    if (NRF_UART0->EVENTS_ERROR) {      // a framing error or an overrun: clear it and go on
        NRF_UART0->ERRORSRC = NRF_UART0->ERRORSRC;
        NRF_UART0->EVENTS_ERROR = 0;
    }
}

void uart_init(void) {
    NRF_P0->OUTSET = 1u << CRAFT_UART_TX;           // idle high before the pin is the UART's
    NRF_P0->PIN_CNF[CRAFT_UART_TX] = GPIO_PIN_CNF_DIR_Output << GPIO_PIN_CNF_DIR_Pos |
                                     GPIO_PIN_CNF_INPUT_Disconnect << GPIO_PIN_CNF_INPUT_Pos;
    NRF_P0->PIN_CNF[CRAFT_UART_RX] = GPIO_PIN_CNF_DIR_Input << GPIO_PIN_CNF_DIR_Pos |
                                     GPIO_PIN_CNF_INPUT_Connect << GPIO_PIN_CNF_INPUT_Pos |
                                     GPIO_PIN_CNF_PULL_Pullup << GPIO_PIN_CNF_PULL_Pos;
    NRF_UART0->PSELTXD = CRAFT_UART_TX;
    NRF_UART0->PSELRXD = CRAFT_UART_RX;
    NRF_UART0->PSELRTS = 0xffffffff;
    NRF_UART0->PSELCTS = 0xffffffff;
    NRF_UART0->CONFIG = 0;
    NRF_UART0->BAUDRATE = UART_BAUDRATE_BAUDRATE_Baud115200;
    NRF_UART0->ENABLE = UART_ENABLE_ENABLE_Enabled;
    NRF_UART0->EVENTS_RXDRDY = 0;
    NRF_UART0->EVENTS_ERROR = 0;
    NRF_UART0->INTENSET = UART_INTENSET_RXDRDY_Msk | UART_INTENSET_ERROR_Msk;
    NVIC_SetPriority(UARTE0_UART0_IRQn, 5);
    NVIC_EnableIRQ(UARTE0_UART0_IRQn);
    NRF_UART0->TASKS_STARTRX = 1;
    NRF_UART0->TASKS_STARTTX = 1;
}

// Each byte waits for the one before it to leave; the watchdog is fed meanwhile, as a long reply takes a while
void uart_write(const void *data, uint32_t n) {
    static bool sent;                   // TXDRDY comes only after a first byte
    for (const uint8_t *p = data; n--; p++) {
        if (sent) {
            while (!NRF_UART0->EVENTS_TXDRDY) NRF_WDT->RR[0] = WDT_RR_RR_Reload;
        }
        NRF_UART0->EVENTS_TXDRDY = 0;
        NRF_UART0->TXD = *p;
        sent = true;
    }
}

// Until the last byte has left: before a restart
void uart_flush(void) {
    for (uint32_t i = 0; i < 100000 && !NRF_UART0->EVENTS_TXDRDY; i++) {}
}

int uart_read(uint8_t *buf, uint32_t max) {
    uint32_t n = 0;
    while (n < max && tail != head) buf[n++] = ring[tail++ % RING];
    return (int)n;
}
