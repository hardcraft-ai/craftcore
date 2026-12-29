// SPDX-License-Identifier: Apache-2.0
// The STM32WBA's two UARTs (USART1, USART2), each with the pins that reach it (pins_*.h). A received byte goes to its owner from the
// interrupt; one with a framing error is none, as when the debugger moves the line at the opening of its port.
#include "hal.h"
#include "stm32wba.h"

#define PARTS 2
static USART_TypeDef *const regs[PARTS + 1] = { NULL, USART1, USART2 };
static const uint8_t irq[PARTS + 1] = { 0, USART1_IRQn, USART2_IRQn };
static void (*volatile taker[PARTS + 1])(int, uint8_t);

static void clock(int part, bool on) {
    volatile uint32_t *const en = part == 1 ? &RCC->APB2ENR : &RCC->APB1ENR1;
    const uint32_t bit = part == 1 ? RCC_APB2ENR_USART1EN : RCC_APB1ENR1_USART2EN;
    if (on) *en |= bit; else *en &= ~bit;
    (void)*en;
}

int wba_uart_open(int tx, int rx, uint32_t baud, void (*in)(int, uint8_t)) {
    static const uint16_t divider[12] = { 1, 2, 4, 6, 8, 10, 12, 16, 32, 64, 128, 256 };
    const int pin[2] = { tx, rx };
    int af[2] = { -1, -1 }, p = 0;
    if (!baud || (tx < 0 && rx < 0)) return -1;
    for (int part = 1; part <= PARTS && !p; part++) {
        if (taker[part]) continue;
        af[0] = wba_route_uart(tx, part, 0);
        af[1] = wba_route_uart(rx, part, 1);
        if ((tx < 0 || af[0] >= 0) && (rx < 0 || af[1] >= 0)) p = part;
    }
    if (!p) return -1;
    uint32_t pre = 0, brr;
    while ((brr = (WBA_CORE_HZ / divider[pre] + baud / 2) / baud) > 65535) if (++pre == 12) return -1;
    if (brr < 16) return -1;
    clock(p, true);
    USART_TypeDef *const u = regs[p];
    u->CR1 = 0;
    u->CR2 = 0;
    u->CR3 = 0;
    u->PRESC = pre;
    u->BRR = brr;
    taker[p] = in;
    for (int i = 0; i < 2; i++) if (pin[i] >= 0) wba_pin_function(pin[i], af[i]);
    u->CR1 = USART_CR1_FIFOEN | USART_CR1_UE | (tx >= 0 ? USART_CR1_TE : 0) | (rx >= 0 ? USART_CR1_RE | USART_CR1_RXNEIE_RXFNEIE : 0);
    NVIC_ClearPendingIRQ((IRQn_Type)irq[p]);
    NVIC_EnableIRQ((IRQn_Type)irq[p]);
    return p;
}

void wba_uart_close(int part) {
    while ((regs[part]->CR1 & USART_CR1_TE) && !(regs[part]->ISR & USART_ISR_TC)) {}
    NVIC_DisableIRQ((IRQn_Type)irq[part]);
    regs[part]->CR1 = 0;
    clock(part, false);
    taker[part] = NULL;
}

bool wba_uart_ready(int part) { return regs[part]->ISR & USART_ISR_TXE_TXFNF; }
void wba_uart_out(int part, uint8_t c) {
    while (!wba_uart_ready(part)) {}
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
void USART2_IRQHandler(void) { taken(2); }

// ---- for hal.h

static uint8_t mine[CRAFT_UARTS];       // the UART of each

static void hal_in(int part, uint8_t c) {
    for (int i = 0; i < CRAFT_UARTS; i++) if (mine[i] == part) craft_hal_uart_in(i, c);
}
int craft_hal_uart_open(int tx, int rx, uint32_t baud) {
    int i = 0;
    while (i < CRAFT_UARTS && mine[i]) i++;
    const int part = i < CRAFT_UARTS ? wba_uart_open(tx, rx, baud, hal_in) : -1;
    if (part < 0) return -1;
    mine[i] = (uint8_t)part;
    return i;
}
void craft_hal_uart_close(int i) {
    wba_uart_close(mine[i]);
    mine[i] = 0;
}
void craft_hal_uart_out(int i, uint8_t c) { wba_uart_out(mine[i], c); }
