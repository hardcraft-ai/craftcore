// SPDX-License-Identifier: Apache-2.0
// The STM32WL3's USART1, with the pins that reach it (pins_*.h); its baud rate counts the fixed 16 MHz. A received byte goes to its owner from the
// interrupt; one with a framing error is none, as when the debugger moves the line at the opening of its port.
#include "hal.h"
#include "stm32wl3.h"

static USART_TypeDef *const regs[2] = { NULL, USART1 };
static void (*volatile taker[2])(int, uint8_t);

static void clock(int part, bool on) {
    (void)part;
    if (on) RCC->APB1ENR |= RCC_APB1ENR_USARTEN; else RCC->APB1ENR &= ~RCC_APB1ENR_USARTEN;
    (void)RCC->APB1ENR;
}

int wl3_uart_open(int tx, int rx, uint32_t baud, void (*in)(int, uint8_t)) {
    const int pin[2] = { tx, rx };
    int af[2] = { -1, -1 }, p = 0;
    if (!baud || (tx < 0 && rx < 0)) return -1;
    for (int part = 1; part <= 1 && !p; part++) {
        if (taker[part]) continue;
        af[0] = wl3_route_uart(tx, part, 0);
        af[1] = wl3_route_uart(rx, part, 1);
        if ((tx < 0 || af[0] >= 0) && (rx < 0 || af[1] >= 0)) p = part;
    }
    if (!p) return -1;
    // a divider before its own, which low speeds take, and a FIFO
    const bool full = true;
    uint32_t pre = 0, brr = (WL3_ROOT_DIV_HZ + baud / 2) / baud;
    if (brr > 65535) { pre = 7; brr = (WL3_ROOT_DIV_HZ / 16 + baud / 2) / baud; }
    if (brr < 16 || brr > 65535) return -1;
    clock(p, true);
    USART_TypeDef *const u = regs[p];
    u->CR1 = 0;
    u->CR2 = 0;
    u->CR3 = 0;
    if (full) u->PRESC = pre;
    u->BRR = brr;
    taker[p] = in;
    for (int i = 0; i < 2; i++) if (pin[i] >= 0) wl3_pin_function(pin[i], af[i]);
    u->CR1 = (full ? USART_CR1_FIFOEN : 0) | USART_CR1_UE | (tx >= 0 ? USART_CR1_TE : 0) | (rx >= 0 ? USART_CR1_RE | USART_CR1_RXNEIE_RXFNEIE : 0);
    NVIC_ClearPendingIRQ(USART1_IRQn);
    NVIC_EnableIRQ(USART1_IRQn);
    return p;
}

void wl3_uart_close(int part) {
    while ((regs[part]->CR1 & USART_CR1_TE) && !(regs[part]->ISR & USART_ISR_TC)) {}
    regs[part]->CR1 = 0;
    clock(part, false);
    taker[part] = NULL;
}

bool wl3_uart_ready(int part) { return regs[part]->ISR & USART_ISR_TXE_TXFNF; }
void wl3_uart_out(int part, uint8_t c) {
    while (!wl3_uart_ready(part)) {}
    regs[part]->TDR = c;
}

static void taken(int part) {
    USART_TypeDef *const u = regs[part];
    uint32_t s;
    while ((s = u->ISR) & USART_ISR_RXNE_RXFNE) {                   // the flags are those of the byte about to be read
        const uint8_t c = (uint8_t)u->RDR;
        if (s & USART_ISR_FE) { u->ICR = USART_ICR_FECF | USART_ICR_NECF; continue; }
        if (taker[part]) taker[part](part, c);
    }
    u->ICR = USART_ICR_ORECF | USART_ICR_NECF;
}
void USART1_IRQHandler(void) { taken(1); }

// ---- for hal.h

static uint8_t mine[CRAFT_UARTS];       // the UART of each

static void hal_in(int part, uint8_t c) {
    for (int i = 0; i < CRAFT_UARTS; i++) if (mine[i] == part) craft_hal_uart_in(i, c);
}
int craft_hal_uart_open(int tx, int rx, uint32_t baud) {
    int i = 0;
    while (i < CRAFT_UARTS && mine[i]) i++;
    const int part = i < CRAFT_UARTS ? wl3_uart_open(tx, rx, baud, hal_in) : -1;
    if (part < 0) return -1;
    mine[i] = (uint8_t)part;
    return i;
}
void craft_hal_uart_close(int i) {
    wl3_uart_close(mine[i]);
    mine[i] = 0;
}
void craft_hal_uart_out(int i, uint8_t c) { wl3_uart_out(mine[i], c); }
