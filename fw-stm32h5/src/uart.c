// SPDX-License-Identifier: Apache-2.0
// The STM32H5's twelve UARTs, each with the pins that reach it (pins_*.h). A received byte goes to its owner from the
// interrupt; one with a framing error is none, as when the debugger moves the line at the opening of its port.
#include "hal.h"
#include "stm32h5.h"

static USART_TypeDef *const regs[13] = {
    NULL, USART1, USART2, USART3, UART4, UART5, USART6, UART7, UART8, UART9, USART10, USART11, UART12,
};
static const uint8_t irq[13] = {
    0, USART1_IRQn, USART2_IRQn, USART3_IRQn, UART4_IRQn, UART5_IRQn, USART6_IRQn, UART7_IRQn, UART8_IRQn, UART9_IRQn,
    USART10_IRQn, USART11_IRQn, UART12_IRQn,
};
static void (*volatile taker[13])(int, uint8_t);

static void clock(int part, bool on) {
    static const struct { uint8_t bus, bit; } at[13] = {            // bus 0: APB1L, 1: APB1H, 2: APB2
        { 0, 0 }, { 2, RCC_APB2ENR_USART1EN_Pos }, { 0, RCC_APB1LENR_USART2EN_Pos }, { 0, RCC_APB1LENR_USART3EN_Pos },
        { 0, RCC_APB1LENR_UART4EN_Pos }, { 0, RCC_APB1LENR_UART5EN_Pos }, { 0, RCC_APB1LENR_USART6EN_Pos },
        { 0, RCC_APB1LENR_UART7EN_Pos }, { 0, RCC_APB1LENR_UART8EN_Pos }, { 1, RCC_APB1HENR_UART9EN_Pos },
        { 0, RCC_APB1LENR_USART10EN_Pos }, { 0, RCC_APB1LENR_USART11EN_Pos }, { 1, RCC_APB1HENR_UART12EN_Pos },
    };
    volatile uint32_t *const en = at[part].bus == 0 ? &RCC->APB1LENR : at[part].bus == 1 ? &RCC->APB1HENR : &RCC->APB2ENR;
    if (on) *en |= 1u << at[part].bit; else *en &= ~(1u << at[part].bit);
    (void)*en;
}

int h5_uart_open(int tx, int rx, uint32_t baud, void (*in)(int, uint8_t)) {
    static const uint16_t divider[12] = { 1, 2, 4, 6, 8, 10, 12, 16, 32, 64, 128, 256 };
    const int pin[2] = { tx, rx };
    int af[2] = { -1, -1 }, p = 0;
    if (!baud || (tx < 0 && rx < 0)) return -1;
    for (int part = 1; part <= 12 && !p; part++) {
        if (taker[part]) continue;
        af[0] = h5_route_uart(tx, part, 0);
        af[1] = h5_route_uart(rx, part, 1);
        if ((tx < 0 || af[0] >= 0) && (rx < 0 || af[1] >= 0)) p = part;
    }
    if (!p) return -1;
    uint32_t pre = 0, brr;
    while ((brr = (H5_CORE_HZ / divider[pre] + baud / 2) / baud) > 65535) if (++pre == 12) return -1;
    if (brr < 16) return -1;
    clock(p, true);
    USART_TypeDef *const u = regs[p];
    u->CR1 = 0;
    u->CR2 = 0;
    u->CR3 = 0;
    u->PRESC = pre;
    u->BRR = brr;
    taker[p] = in;
    for (int i = 0; i < 2; i++) if (pin[i] >= 0) h5_pin_function(pin[i], af[i]);
    u->CR1 = USART_CR1_FIFOEN | USART_CR1_UE | (tx >= 0 ? USART_CR1_TE : 0) | (rx >= 0 ? USART_CR1_RE | USART_CR1_RXNEIE_RXFNEIE : 0);
    NVIC_ClearPendingIRQ((IRQn_Type)irq[p]);
    NVIC_EnableIRQ((IRQn_Type)irq[p]);
    return p;
}

void h5_uart_close(int part) {
    while ((regs[part]->CR1 & USART_CR1_TE) && !(regs[part]->ISR & USART_ISR_TC)) {}
    NVIC_DisableIRQ((IRQn_Type)irq[part]);
    regs[part]->CR1 = 0;
    clock(part, false);
    taker[part] = NULL;
}

bool h5_uart_ready(int part) { return regs[part]->ISR & USART_ISR_TXE_TXFNF; }
void h5_uart_out(int part, uint8_t c) {
    while (!h5_uart_ready(part)) {}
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
#define HANDLER(name, n) void name##_IRQHandler(void) { taken(n); }
HANDLER(USART1, 1) HANDLER(USART2, 2) HANDLER(USART3, 3) HANDLER(UART4, 4) HANDLER(UART5, 5) HANDLER(USART6, 6)
HANDLER(UART7, 7) HANDLER(UART8, 8) HANDLER(UART9, 9) HANDLER(USART10, 10) HANDLER(USART11, 11) HANDLER(UART12, 12)

// ---- for hal.h

static uint8_t mine[CRAFT_UARTS];       // the UART of each

static void hal_in(int part, uint8_t c) {
    for (int i = 0; i < CRAFT_UARTS; i++) if (mine[i] == part) craft_hal_uart_in(i, c);
}
int craft_hal_uart_open(int tx, int rx, uint32_t baud) {
    int i = 0;
    while (i < CRAFT_UARTS && mine[i]) i++;
    const int part = i < CRAFT_UARTS ? h5_uart_open(tx, rx, baud, hal_in) : -1;
    if (part < 0) return -1;
    mine[i] = (uint8_t)part;
    return i;
}
void craft_hal_uart_close(int i) {
    h5_uart_close(mine[i]);
    mine[i] = 0;
}
void craft_hal_uart_out(int i, uint8_t c) { h5_uart_out(mine[i], c); }
