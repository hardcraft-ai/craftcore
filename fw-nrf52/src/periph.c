// SPDX-License-Identifier: Apache-2.0
// The nRF52's and nRF5340's parts for common/hal.h: TIMER1 as the alarm, the SAADC, PWM0 (four pins, one frequency), SPI2,
// and the UART where the line protocol does not have it (an nRF52832 has only that one). All but the ADC take any pins.
#include "hal.h"
#include "nrf52.h"
#if CRAFT_BLE
#include "nrf_sdm.h"
#include "nrf_soc.h"
#endif

#define ANY_PIN(p) ((p) < 0 ? 0xffffffffu : (uint32_t)(p))      // in a PSEL register

// ---- the alarm

void craft_hal_alarm(uint32_t us) {
    NRF_TIMER1->TASKS_STOP = 1;
    NRF_TIMER1->MODE = TIMER_MODE_MODE_Timer;
    NRF_TIMER1->BITMODE = TIMER_BITMODE_BITMODE_32Bit;
    NRF_TIMER1->PRESCALER = 4;                          // 1 MHz
    NRF_TIMER1->SHORTS = TIMER_SHORTS_COMPARE0_STOP_Msk;
    NRF_TIMER1->CC[0] = us;
    NRF_TIMER1->TASKS_CLEAR = 1;
    NRF_TIMER1->EVENTS_COMPARE[0] = 0;
    NRF_TIMER1->INTENSET = TIMER_INTENSET_COMPARE0_Msk;
    NVIC_SetPriority(TIMER1_IRQn, 6);                   // below the SoftDevice's own priorities
    NVIC_EnableIRQ(TIMER1_IRQn);
    NRF_TIMER1->TASKS_START = 1;
}
void TIMER1_IRQHandler(void) {
    if (!NRF_TIMER1->EVENTS_COMPARE[0]) return;
    NRF_TIMER1->EVENTS_COMPARE[0] = 0;
    (void)NRF_TIMER1->EVENTS_COMPARE[0];
    craft_hal_alarmed();
}

// ---- the ADC: AIN0 to AIN7, 0 to 3.6 V against the chip's own reference

static int adc_take(uint32_t input) {
    static volatile int16_t v;                          // written by the ADC itself
    int sum = 0;
    NRF_SAADC->RESOLUTION = SAADC_RESOLUTION_VAL_12bit;
    NRF_SAADC->OVERSAMPLE = 0;
    NRF_SAADC->SAMPLERATE = 0;
    NRF_SAADC->CH[0].PSELN = 0;
    NRF_SAADC->CH[0].PSELP = input;
    NRF_SAADC->CH[0].CONFIG = SAADC_CH_CONFIG_GAIN_Gain1_6 << SAADC_CH_CONFIG_GAIN_Pos
                            | SAADC_CH_CONFIG_TACQ_40us << SAADC_CH_CONFIG_TACQ_Pos;   // 0.6 V inside, against ground
    NRF_SAADC->RESULT.PTR = (uint32_t)&v;
    NRF_SAADC->RESULT.MAXCNT = 1;
    NRF_SAADC->ENABLE = 1;
    for (int i = 0; i < 8; i++) {
        NRF_SAADC->EVENTS_STARTED = 0;
        NRF_SAADC->TASKS_START = 1;
        while (!NRF_SAADC->EVENTS_STARTED) {}
        NRF_SAADC->EVENTS_END = 0;
        NRF_SAADC->TASKS_SAMPLE = 1;
        while (!NRF_SAADC->EVENTS_END) {}
        sum += v;
    }
    NRF_SAADC->EVENTS_STOPPED = 0;
    NRF_SAADC->TASKS_STOP = 1;
    while (!NRF_SAADC->EVENTS_STOPPED) {}
    NRF_SAADC->CH[0].PSELP = 0;
    NRF_SAADC->ENABLE = 0;
    return sum < 0 ? 0 : sum * 3600 / (8 * 4096);
}

int craft_hal_adc(int pin) {
#ifdef NRF5340_XXAA_APPLICATION
    static const int8_t ain[] = { 4, 5, 6, 7, 25, 26, 27, 28 };
#else
    static const int8_t ain[] = { 2, 3, 4, 5, 28, 29, 30, 31 };
#endif
    int ch = 0;
    while (ch < 8 && ain[ch] != pin) ch++;
    return ch == 8 ? -1 : adc_take((uint32_t)ch + 1);
}

int craft_supply(void) { return adc_take(SAADC_CH_PSELP_PSELP_VDD); }

// The temperature, in quarters of a degree. With Bluetooth on, the SoftDevice owns the sensor and reads it for the program.
// An nRF5340 has it on the network core.
#ifdef NRF_TEMP
bool craft_temperature(int *tenths) {
#if CRAFT_BLE
    uint8_t on = 0;
    int32_t q;
    sd_softdevice_is_enabled(&on);
    if (on) {
        if (sd_temp_get(&q) != NRF_SUCCESS) return false;
        *tenths = (int)q * 10 / 4;
        return true;
    }
#endif
    NRF_TEMP->EVENTS_DATARDY = 0;
    NRF_TEMP->TASKS_START = 1;
    while (!NRF_TEMP->EVENTS_DATARDY) {}
    NRF_TEMP->EVENTS_DATARDY = 0;
    *tenths = (int)(int32_t)NRF_TEMP->TEMP * 10 / 4;
    NRF_TEMP->TASKS_STOP = 1;
    return true;
}
#endif

// ---- PWM

bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty) {
    static uint16_t share[4];
    static uint16_t seq[4];                             // read by the PWM itself
    static int8_t on[4] = { -1, -1, -1, -1 };
    static uint32_t top, div;
    int c = -1;
    bool any = false;
    for (int i = 3; i >= 0; i--) if (on[i] < 0) c = i;
    for (int i = 0; i < 4; i++) if (on[i] == pin) c = i;
    if (c < 0) return false;
    if (hz) {
        uint32_t d = 0;
        while (d < 7 && (16000000u >> d) / hz > 32767) d++;
        uint32_t t = (16000000u >> d) / hz;
        if (t > 32767 || t < 3) return false;
        div = d;
        top = t;
    }
    if (NRF_PWM0->ENABLE) {
        NRF_PWM0->EVENTS_STOPPED = 0;
        NRF_PWM0->TASKS_STOP = 1;
        for (int i = 0; i < 100000 && !NRF_PWM0->EVENTS_STOPPED; i++) craft_wait_us(1);
        NRF_PWM0->ENABLE = 0;                           // the pins are read when it is enabled
    }
    on[c] = hz ? (int8_t)pin : -1;
    share[c] = (uint16_t)duty;
    for (int i = 0; i < 4; i++) {
        any |= on[i] >= 0;
        NRF_PWM0->PSEL.OUT[i] = ANY_PIN(on[i]);
        seq[i] = (uint16_t)(0x8000 | (uint32_t)((uint64_t)top * share[i] / 65535));     // high first
    }
    if (!any) return true;
    NRF_PWM0->MODE = PWM_MODE_UPDOWN_Up;
    NRF_PWM0->PRESCALER = div;
    NRF_PWM0->COUNTERTOP = top;
    NRF_PWM0->LOOP = 0;
    NRF_PWM0->DECODER = PWM_DECODER_LOAD_Individual;
    NRF_PWM0->SEQ[0].PTR = (uint32_t)seq;
    NRF_PWM0->SEQ[0].CNT = 4;
    NRF_PWM0->SEQ[0].REFRESH = 0;
    NRF_PWM0->SEQ[0].ENDDELAY = 0;
    NRF_PWM0->ENABLE = 1;
    __DSB();
    NRF_PWM0->TASKS_SEQSTART[0] = 1;                    // and the last values go on
    return true;
}

// ---- SPI

static bool spi_used;
static const uint32_t spi_speed[] = { 0x80000000u, 0x40000000u, 0x20000000u, 0x10000000u, 0x08000000u, 0x04000000u, 0x02000000u };

#ifdef NRF5340_XXAA_APPLICATION
#define SPI_PART NRF_SPIM2
#define SPI_ON   SPIM_ENABLE_ENABLE_Enabled
#else
#define SPI_PART NRF_SPI2
#define SPI_ON   SPI_ENABLE_ENABLE_Enabled
#endif

int craft_hal_spi_open(int sck, int mosi, int miso) {
    if (spi_used) return -1;
    spi_used = true;
    SPI_PART->ENABLE = 0;
    SPI_PART->PSEL.SCK = (uint32_t)sck;
    SPI_PART->PSEL.MOSI = ANY_PIN(mosi);
    SPI_PART->PSEL.MISO = ANY_PIN(miso);
    craft_hal_spi_set(0, 0, 1000000);
    return 0;
}
void craft_hal_spi_close(int p) { (void)p; SPI_PART->ENABLE = 0; spi_used = false; }
void craft_hal_spi_set(int p, int mode, uint32_t hz) {
    (void)p;
    int s = 0;
    while (s < 6 && 8000000u >> s > hz) s++;            // 8 MHz to 125 kHz
    uint32_t c = ((uint32_t)mode & 1) << 1 | ((uint32_t)mode & 2) << 1;
    if (SPI_PART->ENABLE && SPI_PART->CONFIG == c && SPI_PART->FREQUENCY == spi_speed[s]) return;
    SPI_PART->ENABLE = 0;
    SPI_PART->CONFIG = c;
    SPI_PART->FREQUENCY = spi_speed[s];
    craft_pin_write((int)SPI_PART->PSEL.SCK, mode & 2);         // as long as the SPI is off, the pin says how it idles
    SPI_PART->ENABLE = SPI_ON;
}
void craft_hal_spi(int p, const uint8_t *tx, uint8_t *rx, size_t n) {
    (void)p;
#ifdef NRF5340_XXAA_APPLICATION
    static uint8_t out[32], in[32];                     // its own reads and writes reach only RAM
    while (n) {
        size_t k = n < sizeof out ? n : sizeof out;
        for (size_t i = 0; i < k; i++) out[i] = tx ? tx[i] : 0;
        SPI_PART->TXD.PTR = (uint32_t)out;
        SPI_PART->TXD.MAXCNT = k;
        SPI_PART->RXD.PTR = (uint32_t)in;
        SPI_PART->RXD.MAXCNT = k;
        SPI_PART->EVENTS_END = 0;
        __DSB();
        SPI_PART->TASKS_START = 1;
        while (!SPI_PART->EVENTS_END) {}
        __DSB();
        for (size_t i = 0; rx && i < k; i++) rx[i] = in[i];
        if (tx) tx += k;
        if (rx) rx += k;
        n -= k;
    }
#else
    while (n--) {
        SPI_PART->EVENTS_READY = 0;
        SPI_PART->TXD = tx ? *tx++ : 0;
        while (!SPI_PART->EVENTS_READY) {}
        uint8_t in = (uint8_t)SPI_PART->RXD;
        if (rx) *rx++ = in;
    }
#endif
}

// ---- the UART

#if !defined NRF52832_XXAA
static uint32_t baud_bits(uint32_t baud) { return (uint32_t)(((uint64_t)baud << 32) / 16000000 + 0x800) & 0xfffff000u; }
#endif

#ifdef NRF5340_XXAA_APPLICATION
static bool uart_used;
static volatile uint8_t uart_rx, uart_tx;               // a byte at a time, by its own reads and writes of RAM

void SERIAL1_IRQHandler(void) {
    if (NRF_UARTE1->EVENTS_ENDRX) {
        uint8_t c = uart_rx;
        NRF_UARTE1->EVENTS_ENDRX = 0;
        craft_hal_uart_in(0, c);
    }
    if (NRF_UARTE1->EVENTS_ERROR) {
        NRF_UARTE1->ERRORSRC = NRF_UARTE1->ERRORSRC;
        NRF_UARTE1->EVENTS_ERROR = 0;
    }
}
int craft_hal_uart_open(int tx, int rx, uint32_t baud) {
    if (uart_used || baud > 1000000) return -1;
    uart_used = true;
    NRF_UARTE1->PSEL.TXD = ANY_PIN(tx);
    NRF_UARTE1->PSEL.RXD = ANY_PIN(rx);
    NRF_UARTE1->PSEL.RTS = NRF_UARTE1->PSEL.CTS = ANY_PIN(-1);
    NRF_UARTE1->CONFIG = 0;
    NRF_UARTE1->BAUDRATE = baud_bits(baud);
    NRF_UARTE1->ENABLE = UARTE_ENABLE_ENABLE_Enabled;
    NRF_UARTE1->EVENTS_ENDTX = 1;                       // the first byte has none to wait for
    if (rx < 0) return 0;
    NRF_UARTE1->RXD.PTR = (uint32_t)&uart_rx;
    NRF_UARTE1->RXD.MAXCNT = 1;
    NRF_UARTE1->SHORTS = UARTE_SHORTS_ENDRX_STARTRX_Msk;
    NRF_UARTE1->EVENTS_ENDRX = 0;
    NRF_UARTE1->EVENTS_ERROR = 0;
    NRF_UARTE1->INTENSET = UARTE_INTENSET_ENDRX_Msk | UARTE_INTENSET_ERROR_Msk;
    NVIC_SetPriority(SERIAL1_IRQn, 5);
    NVIC_EnableIRQ(SERIAL1_IRQn);
    NRF_UARTE1->TASKS_STARTRX = 1;
    return 0;
}
void craft_hal_uart_out(int u, uint8_t c) {
    (void)u;
    while (!NRF_UARTE1->EVENTS_ENDTX) {}
    NRF_UARTE1->EVENTS_ENDTX = 0;
    uart_tx = c;
    NRF_UARTE1->TXD.PTR = (uint32_t)&uart_tx;
    NRF_UARTE1->TXD.MAXCNT = 1;
    __DSB();
    NRF_UARTE1->TASKS_STARTTX = 1;
}
void craft_hal_uart_close(int u) {
    (void)u;
    while (!NRF_UARTE1->EVENTS_ENDTX) {}
    NRF_UARTE1->INTENCLR = 0xffffffff;
    NRF_UARTE1->SHORTS = 0;
    if (NRF_UARTE1->PSEL.RXD != ANY_PIN(-1)) {
        NRF_UARTE1->EVENTS_RXTO = 0;
        NRF_UARTE1->TASKS_STOPRX = 1;
        for (int i = 0; i < 10000 && !NRF_UARTE1->EVENTS_RXTO; i++) craft_wait_us(1);
    }
    NRF_UARTE1->EVENTS_TXSTOPPED = 0;
    NRF_UARTE1->TASKS_STOPTX = 1;
    for (int i = 0; i < 10000 && !NRF_UARTE1->EVENTS_TXSTOPPED; i++) craft_wait_us(1);
    NRF_UARTE1->ENABLE = 0;
    uart_used = false;
}
#elif !CRAFT_UART
static bool uart_used, uart_sent;

void UARTE0_UART0_IRQHandler(void) {
    while (NRF_UART0->EVENTS_RXDRDY) {
        NRF_UART0->EVENTS_RXDRDY = 0;
        craft_hal_uart_in(0, (uint8_t)NRF_UART0->RXD);
    }
    if (NRF_UART0->EVENTS_ERROR) {
        NRF_UART0->ERRORSRC = NRF_UART0->ERRORSRC;
        NRF_UART0->EVENTS_ERROR = 0;
    }
}
int craft_hal_uart_open(int tx, int rx, uint32_t baud) {
    if (uart_used || baud > 1000000) return -1;
    uart_used = true;
    uart_sent = false;
    NRF_UART0->PSELTXD = ANY_PIN(tx);
    NRF_UART0->PSELRXD = ANY_PIN(rx);
    NRF_UART0->PSELRTS = NRF_UART0->PSELCTS = ANY_PIN(-1);
    NRF_UART0->CONFIG = 0;
    NRF_UART0->BAUDRATE = baud_bits(baud);
    NRF_UART0->ENABLE = UART_ENABLE_ENABLE_Enabled;
    NRF_UART0->EVENTS_RXDRDY = 0;
    NRF_UART0->EVENTS_ERROR = 0;
    NRF_UART0->EVENTS_TXDRDY = 0;
    NRF_UART0->INTENSET = UART_INTENSET_RXDRDY_Msk | UART_INTENSET_ERROR_Msk;
    NVIC_SetPriority(UARTE0_UART0_IRQn, 5);
    NVIC_EnableIRQ(UARTE0_UART0_IRQn);
    if (rx >= 0) NRF_UART0->TASKS_STARTRX = 1;
    NRF_UART0->TASKS_STARTTX = 1;
    return 0;
}
static void uart_wait(void) { while (uart_sent && !NRF_UART0->EVENTS_TXDRDY) {} }
void craft_hal_uart_out(int u, uint8_t c) {
    (void)u;
    uart_wait();
    NRF_UART0->EVENTS_TXDRDY = 0;
    NRF_UART0->TXD = c;
    uart_sent = true;
}
void craft_hal_uart_close(int u) {
    (void)u;
    uart_wait();
    NRF_UART0->INTENCLR = 0xffffffff;
    NRF_UART0->TASKS_STOPRX = 1;
    NRF_UART0->TASKS_STOPTX = 1;
    NRF_UART0->ENABLE = 0;
    uart_used = false;
}
#endif
