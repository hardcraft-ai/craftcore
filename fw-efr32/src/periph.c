// SPDX-License-Identifier: Apache-2.0
// The EFR32MG22's and SiMG301's parts for common/hal.h: TIMER1 as the alarm, PWM on TIMER0 (three pins, one frequency),
// a UART and an SPI (USART1 and USART0, or EUSART1 and EUSART2), and the ADC (IADC0 or ADC0). Any
// pins will do.
#include "efr32.h"
#include "hal.h"

#ifdef CRAFT_SERIES3
#define HZ        38000000u                             // the HFRCO as a restart leaves it
#define PWM_ROUTE (&GPIO->TIMER0ROUTE[0])
#define PWM_PIN0  GPIO_TIMER0_ROUTEEN_CC0PEN
#else
#define HZ        19000000u                             // the timers', the ADC's and the EUSARTs': the HFRCO
#define BUS_HZ    20000000u                             // the USARTs': the core's, from the FSRCO
#define PWM_ROUTE (&GPIO->TIMERROUTE[0])
#define PWM_PIN0  GPIO_TIMER_ROUTEEN_CC0PEN
#endif
#define PORT_C 32                                        // PC0's number: A and B come before it
#define PLACE(pin) ((uint32_t)((pin) >> 4) | (uint32_t)((pin) & 15) << 16)      // in a route register: port, pin

// ---- the temperature: the energy management unit measures it by itself, in quarters of a kelvin

bool craft_temperature(int *tenths) {
    *tenths = (int)((EMU->TEMP & (_EMU_TEMP_TEMP_MASK | _EMU_TEMP_TEMPLSB_MASK)) * 10 / 4) - 2732;
    return true;
}

// ---- the alarm

void craft_hal_alarm(uint32_t us) {
    static bool ready;
    if (!ready) {
        CMU->CLKEN0_SET = CMU_CLKEN0_TIMER1;
        TIMER1->CFG = TIMER_CFG_MODE_UP | TIMER_CFG_OSMEN | (HZ / 1000000 - 1) << _TIMER_CFG_PRESC_SHIFT;
        TIMER1->EN_SET = TIMER_EN_EN;
        TIMER1->IEN = TIMER_IEN_OF;
        NVIC_EnableIRQ(TIMER1_IRQn);
        ready = true;
    }
    TIMER1->CMD = TIMER_CMD_STOP;
    while (TIMER1->STATUS & TIMER_STATUS_SYNCBUSY) {}
    TIMER1->CNT = 0;
    TIMER1->TOP = us;
    TIMER1->IF_CLR = TIMER_IF_OF;
    TIMER1->CMD = TIMER_CMD_START;
}
void TIMER1_IRQHandler(void) { TIMER1->IF_CLR = TIMER_IF_OF; craft_hal_alarmed(); }

// ---- PWM

bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty) {
    static int8_t on[3] = { -1, -1, -1 };
    static uint16_t share[3];
    static bool ready;
    volatile uint32_t *const place = &PWM_ROUTE->CC0ROUTE;
    int c = -1;
    for (int i = 2; i >= 0; i--) if (on[i] < 0) c = i;
    for (int i = 0; i < 3; i++) if (on[i] == pin) c = i;
    if (c < 0 || hz > HZ / 2) return false;
    if (!hz) {
        PWM_ROUTE->ROUTEEN &= ~(PWM_PIN0 << c);
        on[c] = -1;
        return true;
    }
    if (!ready) {
        CMU->CLKEN0_SET = CMU_CLKEN0_TIMER0;
        TIMER0->CFG = TIMER_CFG_MODE_UP;
        for (int i = 0; i < 3; i++) TIMER0->CC[i].CFG = TIMER_CC_CFG_MODE_PWM;
        TIMER0->EN_SET = TIMER_EN_EN;
        ready = true;
    }
    const uint32_t top = HZ / hz;                       // of 32 bits: no prescaler
    share[c] = (uint16_t)duty;
    if (TIMER0->STATUS & TIMER_STATUS_RUNNING) {        // taken into use at the period's end
        TIMER0->TOPB = top - 1;
        for (int i = 0; i < 3; i++) TIMER0->CC[i].OCB = (uint32_t)((uint64_t)top * share[i] / 65535);
    } else {
        TIMER0->TOP = top - 1;
        for (int i = 0; i < 3; i++) TIMER0->CC[i].OC = (uint32_t)((uint64_t)top * share[i] / 65535);
        TIMER0->CMD = TIMER_CMD_START;
    }
    craft_pin_write(pin, false);
    craft_pin_mode(pin, CRAFT_PIN_OUT);
    place[c] = PLACE(pin);
    PWM_ROUTE->ROUTEEN |= PWM_PIN0 << c;
    on[c] = (int8_t)pin;
    return true;
}

static bool uart_used, spi_used;

#ifndef CRAFT_SERIES3

// ---- the ADC: one conversion in the IADC's single queue, through a gain of a half, against the chip's own 1.21 V; what
// is above its 2.42 V, against the supply, which is measured first (a quarter of it, as the part offers it)

static void adc_off(void) {
    IADC0->EN_CLR = IADC_EN_EN;
#ifdef IADC_EN_DISABLING
    while (IADC0->EN & IADC_EN_DISABLING) {}            // until then the next write to EN is a bus fault
#endif
}

static int adc_take(uint32_t from, uint32_t reference, uint32_t mv) {       // mv: the reference's; returns millivolts
    uint32_t sum = 0;
    adc_off();
    IADC0->CTRL = (HZ / 1000000) << _IADC_CTRL_TIMEBASE_SHIFT;          // clocks in a microsecond, for its warming up
    IADC0->CFG[0].CFG = reference << _IADC_CFG_REFSEL_SHIFT | _IADC_CFG_ANALOGGAIN_ANAGAIN0P5 << _IADC_CFG_ANALOGGAIN_SHIFT
                      | _IADC_CFG_OSRHS_HISPD2 << _IADC_CFG_OSRHS_SHIFT | _IADC_CFG_TWOSCOMPL_FORCEUNIPOLAR << _IADC_CFG_TWOSCOMPL_SHIFT;
    // The factory's gain for this setting: 13 bits of it, and the top three as one. And the offset, in steps of the
    // range / 2^19: the factory's, told for 1.25 V in steps four times as large, and 81920 the part has by its way of
    // working with two samples to a result (a sixth of the range: without this, 0 V reads as 377 mV)
    const int32_t gain = (DEVINFO->IADC0GAIN0 >> _DEVINFO_IADC0GAIN0_GAINCANA1_SHIFT) & 0xffff;
    const int32_t own = (int16_t)(DEVINFO->IADC0NORMALOFFSETCAL0 >> _DEVINFO_IADC0NORMALOFFSETCAL0_OFFSETANA1NORM_SHIFT);
    const int32_t offset = (int32_t)(((int64_t)(own * 4 * 1250 / (int32_t)mv + 81920 + 524288) * gain) >> 15) - 524288;
    IADC0->CFG[0].SCALE = ((uint32_t)gain & 0x1fff) << _IADC_SCALE_GAIN13LSB_SHIFT
                        | (uint32_t)(gain >> 15) << _IADC_SCALE_GAIN3MSB_SHIFT | ((uint32_t)-offset & 0x3ffff);
    IADC0->CFG[0].SCHED = (HZ + 4999999) / 5000000 - 1; // 5 MHz at most with this gain
    IADC0->SINGLEFIFOCFG = 0;                           // 12 bits, to the right
    IADC0->EN_SET = IADC_EN_EN;
    IADC0->SINGLE = from | 1u << _IADC_SINGLE_PINNEG_SHIFT;
    for (int i = 0; i < 9; i++) {
        IADC0->IF_CLR = IADC_IF_SINGLEDONE;             // the FIFO's own flag still tells of the result before for a moment
        IADC0->CMD = IADC_CMD_SINGLESTART;
        while (!(IADC0->IF & IADC_IF_SINGLEDONE) || !(IADC0->STATUS & IADC_STATUS_SINGLEFIFODV)) {}
        uint32_t v = IADC0->SINGLEFIFODATA & 0xfff;
        if (i) sum += v;
    }
    adc_off();
    return (int)(sum * mv / (4 * 4095));
}

int craft_hal_adc(int pin) {
    const int port = pin >> 4, odd = pin & 1;
    const uint32_t from = (_IADC_SINGLE_PORTPOS_PORTA + (uint32_t)port) << _IADC_SINGLE_PORTPOS_SHIFT
                        | (uint32_t)(pin & 15) << _IADC_SINGLE_PINPOS_SHIFT;
    CMU->CLKEN0_SET = CMU_CLKEN0_IADC0;
    // The pin's analog bus to the ADC: one for the even and one for the odd pins of A, of B, and of C and D together
    volatile uint32_t *const bus = port == 0 ? &GPIO->ABUSALLOC : port == 1 ? &GPIO->BBUSALLOC : &GPIO->CDBUSALLOC;
    *bus |= 1u << 16 * odd;
    int v = adc_take(from, _IADC_CFG_REFSEL_VBGR, 1210);
    if (v > 2400) {
        int supply = 4 * adc_take(_IADC_SINGLE_PORTPOS_SUPPLY << _IADC_SINGLE_PORTPOS_SHIFT, _IADC_CFG_REFSEL_VBGR, 1210);
        v = adc_take(from, _IADC_CFG_REFSEL_VDDX, (uint32_t)supply);
    }
    *bus &= ~(1u << 16 * odd);
    return v;
}

#else

// ---- the ADC: ADC0, the first entry of its scan table. A pin is measured against the supply, and the supply (a quarter
// of it, as the part offers it) against the chip's own 1.21 V, both with a gain of a half. The gain of 0.3125 would do
// it in one, but is a tenth off without the factory's trim, which is behind the security core.

static uint32_t adc_take(uint32_t from, uint32_t reference) {
    ADC0->EN_CLR = ADC_EN_EN;                           // the table and the settings change only while it is off
    while (ADC0->EN & ADC_EN_DISABLING) {}
    ADC0->CTRL = (HZ / 1000000) << _ADC_CTRL_TIMEBASE_SHIFT | 3u << _ADC_CTRL_ADCPRESCALE_SHIFT | reference << _ADC_CTRL_REFSEL_SHIFT;
    ADC0->CFG[0].CFG = _ADC_CFG_ANALOGGAIN_GAIN_0_5 << _ADC_CFG_ANALOGGAIN_SHIFT | _ADC_CFG_AVERAGESEL_X16 << _ADC_CFG_AVERAGESEL_SHIFT
                     | 15u << _ADC_CFG_ATIME_SHIFT;
    ADC0->SCANFIFOCFG = _ADC_SCANFIFOCFG_ALIGNMENT_RIGHT16 << _ADC_SCANFIFOCFG_ALIGNMENT_SHIFT;
    ADC0->SCANTABLE[0].SCAN = from;
    ADC0->EN_SET = ADC_EN_EN;
    ADC0->CMD = ADC_CMD_SCANFIFOFLUSH;
    while (ADC0->STATUS & ADC_STATUS_SCANFIFOFLUSHING) {}
    ADC0->MASKREQ = 1;
    ADC0->CMD = ADC_CMD_SCANSTART;
    while (!(ADC0->SCANFIFOSTAT & _ADC_SCANFIFOSTAT_FIFOREADCNT_MASK)) {}
    uint32_t v = ADC0->SCANFIFODATA & 0xffff;
    ADC0->EN_CLR = ADC_EN_EN;
    return v;
}

int craft_hal_adc(int pin) {
    const int port = pin >> 4, odd = pin & 1;
    volatile uint32_t *const bus = port == 0 ? &GPIO->ABUSALLOC : port == 1 ? &GPIO->BBUSALLOC : &GPIO->CDBUSALLOC;
    CMU->CLKEN0_SET = CMU_CLKEN0_ADC0;
    uint32_t supply = adc_take(_ADC_SCAN_PORTPOS_SUPPLY << _ADC_SCAN_PORTPOS_SHIFT, _ADC_CTRL_REFSEL_VREFINT) * 9680u >> 16;
    *bus |= 1u << 16 * odd;
    uint32_t v = adc_take((_ADC_SCAN_PORTPOS_PORTA + (uint32_t)port) << _ADC_SCAN_PORTPOS_SHIFT
                          | (uint32_t)(pin & 15) << _ADC_SCAN_PINPOS_SHIFT, _ADC_CTRL_REFSEL_VDDA);
    *bus &= ~(1u << 16 * odd);
    return (int)(v * supply >> 15);
}

#endif

#ifdef CRAFT_EUSART

// ---- the UART and the SPI: EUSART1 and EUSART2, whose settings change only while they are off

static void off(EUSART_TypeDef *e) {
    e->EN_CLR = EUSART_EN_EN;
    while (e->EN & EUSART_EN_DISABLING) {}
}
static void start(EUSART_TypeDef *e, uint32_t rx_tx) {
    while (e->SYNCBUSY) {}
    e->CMD = rx_tx;
    while (e->SYNCBUSY) {}
}

int craft_hal_uart_open(int tx, int rx, uint32_t baud) {
    if (uart_used || baud > HZ / 16) return -1;
    uart_used = true;
    CMU->CLKEN1_SET = CMU_CLKEN1_EUSART1;
    off(EUSART1);
    EUSART1->CFG0 = 0;                                  // asynchronous, 16 samples a bit
    EUSART1->CFG1 = 0;
    EUSART1->FRAMECFG = EUSART_FRAMECFG_DATABITS_EIGHT | EUSART_FRAMECFG_PARITY_NONE | EUSART_FRAMECFG_STOPBITS_ONE;
    EUSART1->EN_SET = EUSART_EN_EN;
    EUSART1->CLKDIV = (uint32_t)((256ull * HZ / (16ull * baud)) - 256) & _EUSART_CLKDIV_DIV_MASK;
    start(EUSART1, (tx >= 0 ? EUSART_CMD_TXEN : 0) | (rx >= 0 ? EUSART_CMD_RXEN : 0));
    if (tx >= 0) GPIO->EUSARTROUTE[1].TXROUTE = PLACE(tx);
    if (rx >= 0) GPIO->EUSARTROUTE[1].RXROUTE = PLACE(rx);
    GPIO->EUSARTROUTE[1].ROUTEEN = (tx >= 0 ? GPIO_EUSART_ROUTEEN_TXPEN : 0) | (rx >= 0 ? GPIO_EUSART_ROUTEEN_RXPEN : 0);
    EUSART1->IEN = EUSART_IEN_RXFL;
    NVIC_EnableIRQ(EUSART1_RX_IRQn);
    return 0;
}
void EUSART1_RX_IRQHandler(void) {
    while (EUSART1->STATUS & EUSART_STATUS_RXFL) craft_hal_uart_in(0, (uint8_t)EUSART1->RXDATA);
    EUSART1->IF_CLR = EUSART_IF_RXFL;
}
void craft_hal_uart_close(int u) {
    (void)u;
    while (!(EUSART1->STATUS & EUSART_STATUS_TXIDLE)) {}
    EUSART1->IEN = 0;
    GPIO->EUSARTROUTE[1].ROUTEEN = 0;
    off(EUSART1);
    uart_used = false;
}
void craft_hal_uart_out(int u, uint8_t c) {
    (void)u;
    while (!(EUSART1->STATUS & EUSART_STATUS_TXFL)) {}
    EUSART1->TXDATA = c;
}

#else

// ---- the UART: USART1, which reaches ports A and B only: led to another it stays silent

int craft_hal_uart_open(int tx, int rx, uint32_t baud) {
    if (uart_used || baud > BUS_HZ / 16 || tx >= PORT_C || rx >= PORT_C) return -1;
    uart_used = true;
    CMU->CLKEN0_SET = CMU_CLKEN0_USART1;
    USART1->EN_SET = USART_EN_EN;
    USART1->CMD = USART_CMD_RXDIS | USART_CMD_TXDIS | USART_CMD_CLEARTX | USART_CMD_CLEARRX;
    USART1->CTRL = USART_CTRL_OVS_X16;
    USART1->FRAME = USART_FRAME_DATABITS_EIGHT | USART_FRAME_PARITY_NONE | USART_FRAME_STOPBITS_ONE;
    USART1->CLKDIV = (uint32_t)((256ull * BUS_HZ / (16ull * baud)) - 256) & _USART_CLKDIV_DIV_MASK;
    if (tx >= 0) GPIO->USARTROUTE[1].TXROUTE = PLACE(tx);
    if (rx >= 0) GPIO->USARTROUTE[1].RXROUTE = PLACE(rx);
    GPIO->USARTROUTE[1].ROUTEEN = (tx >= 0 ? GPIO_USART_ROUTEEN_TXPEN : 0) | (rx >= 0 ? GPIO_USART_ROUTEEN_RXPEN : 0);
    USART1->CMD = (tx >= 0 ? USART_CMD_TXEN : 0) | (rx >= 0 ? USART_CMD_RXEN : 0);
    USART1->IEN = USART_IEN_RXDATAV;
    NVIC_EnableIRQ(USART1_RX_IRQn);
    return 0;
}
void USART1_RX_IRQHandler(void) {
    while (USART1->STATUS & USART_STATUS_RXDATAV) craft_hal_uart_in(0, (uint8_t)USART1->RXDATA);
}
void craft_hal_uart_close(int u) {
    (void)u;
    while (!(USART1->STATUS & USART_STATUS_TXIDLE)) {}
    USART1->IEN = 0;
    USART1->CMD = USART_CMD_RXDIS | USART_CMD_TXDIS;
    GPIO->USARTROUTE[1].ROUTEEN = 0;
    USART1->EN_CLR = USART_EN_EN;
    uart_used = false;
}
void craft_hal_uart_out(int u, uint8_t c) {
    (void)u;
    while (!(USART1->STATUS & USART_STATUS_TXBL)) {}
    USART1->TXDATA = c;
}

#endif

#ifdef CRAFT_SERIES3

// EUSART2 reaches ports C and D only: with its clock led to another, a transfer never ends
int craft_hal_spi_open(int sck, int mosi, int miso) {
    if (spi_used || sck < PORT_C || (mosi >= 0 && mosi < PORT_C) || (miso >= 0 && miso < PORT_C)) return -1;
    spi_used = true;
    CMU->CLKEN1_SET = CMU_CLKEN1_EUSART2;
    craft_hal_spi_set(0, 0, 1000000);
    GPIO->EUSARTROUTE[2].SCLKROUTE = PLACE(sck);
    if (mosi >= 0) GPIO->EUSARTROUTE[2].TXROUTE = PLACE(mosi);
    if (miso >= 0) GPIO->EUSARTROUTE[2].RXROUTE = PLACE(miso);
    GPIO->EUSARTROUTE[2].ROUTEEN = GPIO_EUSART_ROUTEEN_SCLKPEN | (mosi >= 0 ? GPIO_EUSART_ROUTEEN_TXPEN : 0)
                                 | (miso >= 0 ? GPIO_EUSART_ROUTEEN_RXPEN : 0);
    return 0;
}
void craft_hal_spi_close(int p) {
    (void)p;
    GPIO->EUSARTROUTE[2].ROUTEEN = 0;
    off(EUSART2);
    spi_used = false;
}
void craft_hal_spi_set(int p, int mode, uint32_t hz) {
    (void)p;
    uint32_t div = (HZ + hz - 1) / hz;
    div = div > 256 ? 256 : div < 2 ? 2 : div;
    uint32_t c = EUSART_CFG2_MASTER | (mode & 2 ? EUSART_CFG2_CLKPOL : 0) | (mode & 1 ? EUSART_CFG2_CLKPHA : 0)
               | (div - 1) << _EUSART_CFG2_SDIV_SHIFT;
    if (EUSART2->EN & EUSART_EN_EN && EUSART2->CFG2 == c) return;
    off(EUSART2);
    EUSART2->CFG0 = EUSART_CFG0_SYNC | EUSART_CFG0_MSBF;
    EUSART2->CFG1 = 0;
    EUSART2->CFG2 = c;
    EUSART2->FRAMECFG = EUSART_FRAMECFG_DATABITS_EIGHT;
    EUSART2->EN_SET = EUSART_EN_EN;
    start(EUSART2, EUSART_CMD_TXEN | EUSART_CMD_RXEN);
}
void craft_hal_spi(int p, const uint8_t *tx, uint8_t *rx, size_t n) {
    (void)p;
    while (n--) {
        EUSART2->TXDATA = tx ? *tx++ : 0;
        while (!(EUSART2->STATUS & EUSART_STATUS_RXFL)) {}
        uint8_t in = (uint8_t)EUSART2->RXDATA;
        if (rx) *rx++ = in;
    }
}

#else

// ---- the SPI: USART0

int craft_hal_spi_open(int sck, int mosi, int miso) {
    if (spi_used) return -1;
    spi_used = true;
    CMU->CLKEN0_SET = CMU_CLKEN0_USART0;
    USART0->EN_SET = USART_EN_EN;
    USART0->FRAME = USART_FRAME_DATABITS_EIGHT | USART_FRAME_PARITY_NONE | USART_FRAME_STOPBITS_ONE;
    craft_hal_spi_set(0, 0, 1000000);
    USART0->CMD = USART_CMD_MASTEREN | USART_CMD_TXEN | USART_CMD_RXEN;
    GPIO->USARTROUTE[0].CLKROUTE = PLACE(sck);
    if (mosi >= 0) GPIO->USARTROUTE[0].TXROUTE = PLACE(mosi);
    if (miso >= 0) GPIO->USARTROUTE[0].RXROUTE = PLACE(miso);
    GPIO->USARTROUTE[0].ROUTEEN = GPIO_USART_ROUTEEN_CLKPEN | (mosi >= 0 ? GPIO_USART_ROUTEEN_TXPEN : 0)
                                | (miso >= 0 ? GPIO_USART_ROUTEEN_RXPEN : 0);
    return 0;
}
void craft_hal_spi_close(int p) {
    (void)p;
    GPIO->USARTROUTE[0].ROUTEEN = 0;
    USART0->CMD = USART_CMD_RXDIS | USART_CMD_TXDIS;
    USART0->EN_CLR = USART_EN_EN;
    spi_used = false;
}
void craft_hal_spi_set(int p, int mode, uint32_t hz) {
    (void)p;
    uint32_t half = (BUS_HZ / 2 + hz - 1) / hz;             // clock / (2 x half)
    USART0->CTRL = USART_CTRL_SYNC | USART_CTRL_MSBF | (mode & 2 ? USART_CTRL_CLKPOL : 0) | (mode & 1 ? USART_CTRL_CLKPHA : 0);
    USART0->CLKDIV = ((half - 1) << 8) & _USART_CLKDIV_DIV_MASK;
}
void craft_hal_spi(int p, const uint8_t *tx, uint8_t *rx, size_t n) {
    (void)p;
    while (n--) {
        USART0->TXDATA = tx ? *tx++ : 0;
        while (!(USART0->STATUS & USART_STATUS_RXDATAV)) {}
        uint8_t in = (uint8_t)USART0->RXDATA;
        if (rx) *rx++ = in;
    }
}

#endif
