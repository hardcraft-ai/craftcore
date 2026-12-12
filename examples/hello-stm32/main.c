// SPDX-License-Identifier: Apache-2.0
// hello: an STM32 board to try craftcore with. Everything craftcore gives (++id, ++ver, ++led, ++dfu), and a few
// commands of its own that need nothing wired to the board:
//
//   ++blink [ms]        blink the LED every ms milliseconds; 0 stops
//   ++temp              the chip's own temperature, in degrees Celsius
//   ++vdd               the supply voltage, measured against the chip's own reference
//   ++pin PA5 [0|1|in|up|down]   set a pin high or low, or make it an input (with a pull-up or pull-down); alone: read it
//   ++watch [ms]        a line with the temperature every ms milliseconds, until ++watch 0
//
// Any other line is answered with "hello, " and the line.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "stm32f0xx.h"

static uint32_t blink_ms, watch_ms, blink_at, watch_at;
static craft_link_t watch_link;

// ---- the ADC on its two inner channels: 16 the temperature sensor, 17 the voltage reference

static void adc_init(void) {
    RCC->APB2ENR |= RCC_APB2ENR_ADCEN;
    ADC1->CFGR2 = ADC_CFGR2_CKMODE_1;               // PCLK / 4 = 12 MHz, within the ADC's 14 MHz
    ADC1->CR = ADC_CR_ADCAL;                        // calibrate, with the ADC off
    while (ADC1->CR & ADC_CR_ADCAL) {}
    ADC1->SMPR = ADC_SMPR_SMP;                      // the longest sampling: the sensor needs over 4 µs
    ADC->CCR |= ADC_CCR_TSEN | ADC_CCR_VREFEN;
    ADC1->ISR = ADC_ISR_ADRDY;
    ADC1->CR = ADC_CR_ADEN;
    while (!(ADC1->ISR & ADC_ISR_ADRDY)) {}
}

static int adc_read(int channel) {
    ADC1->CHSELR = 1u << channel;
    ADC1->CR |= ADC_CR_ADSTART;
    while (!(ADC1->ISR & ADC_ISR_EOC)) {}
    return (int)ADC1->DR;
}

// Factory readings taken at 3.3 V: the reference, and the sensor at 30 and 110 °C (the reference manual's addresses)
#define VREFINT_CAL (*(const uint16_t *)0x1FFFF7BAu)
#define TS_CAL1     (*(const uint16_t *)0x1FFFF7B8u)
#define TS_CAL2     (*(const uint16_t *)0x1FFFF7C2u)

// Supply in millivolts: the reference read now against its reading at 3.3 V
static int vdd_mv(void) { return 3300 * VREFINT_CAL / adc_read(17); }

// Temperature in tenths of a degree, the sensor's reading scaled to 3.3 V first
static int temp_tenths(void) {
    int raw = adc_read(16) * vdd_mv() / 3300;
    return 300 + (raw - TS_CAL1) * 800 / (TS_CAL2 - TS_CAL1);
}

static void reply_tenths(const char *prefix, int v, const char *unit, craft_link_t to) {
    char b[48];
    snprintf(b, sizeof b, "%s%s%d.%d%s\n", prefix, v < 0 ? "-" : "", abs(v) / 10, abs(v) % 10, unit);
    if (to) craft_send(to, b); else craft_reply(b);
}

// ---- pins by name: PA0..PF15

static bool pin(const char *a) {
    if (!a || a[0] != 'P' || a[1] < 'A' || a[1] > 'F') { craft_reply("error: ++pin PA5 [0|1|in|up|down]\n"); return true; }
    int port = a[1] - 'A';
    char *end;
    long n = strtol(a + 2, &end, 10);
    if (end == a + 2 || n < 0 || n > 15) { craft_reply("error: ++pin PA5 [0|1|in|up|down], pins 0..15\n"); return true; }
    while (*end == ' ') end++;
    if (port == 0 && n >= 11 && n <= 14 && *end) {
        // USB (PA11, PA12) and the debug port (PA13, PA14)
        craft_reply("error: that pin belongs to USB or the debug port; read it only\n");
        return true;
    }
    GPIO_TypeDef *g = (GPIO_TypeDef *)(GPIOA_BASE + 0x400u * port);
    RCC->AHBENR |= RCC_AHBENR_GPIOAEN << port;
    uint32_t two = 3u << 2 * n;
    if (!strcmp(end, "1") || !strcmp(end, "0")) {
        g->BSRR = end[0] == '1' ? 1u << n : 1u << (n + 16);
        g->MODER = (g->MODER & ~two) | (1u << 2 * n);
    } else if (!strcmp(end, "in") || !strcmp(end, "up") || !strcmp(end, "down")) {
        g->MODER &= ~two;
        g->PUPDR = (g->PUPDR & ~two) | ((end[0] == 'u' ? 1u : end[0] == 'd' ? 2u : 0u) << 2 * n);
    } else if (*end) {
        craft_reply("error: ++pin PA5 [0|1|in|up|down]\n");
        return true;
    }
    char b[24];
    snprintf(b, sizeof b, "P%c%ld %d\n", 'A' + port, n, (int)((g->IDR >> n) & 1));
    craft_reply(b);
    return true;
}

static bool command(const char *line) {
    const char *a;
    if (craft_is_cmd(line, "blink", &a)) {
        blink_ms = a ? (uint32_t)atoi(a) : 250;
        blink_at = craft_ms();
        if (!blink_ms) craft_led(false);
        craft_reply_int((int)blink_ms);
    } else if (craft_is_cmd(line, "temp", &a)) {
        reply_tenths("", temp_tenths(), "", 0);
    } else if (craft_is_cmd(line, "vdd", &a)) {
        int mv = vdd_mv();
        char b[24];
        snprintf(b, sizeof b, "%d.%03d\n", mv / 1000, mv % 1000);
        craft_reply(b);
    } else if (craft_is_cmd(line, "pin", &a)) {
        return pin(a);
    } else if (craft_is_cmd(line, "watch", &a)) {
        watch_ms = a ? (uint32_t)atoi(a) : 1000;
        if (watch_ms && watch_ms < 50) watch_ms = 50;
        watch_link = craft_link();
        watch_at = craft_ms();
        craft_reply_int((int)watch_ms);
    } else {
        return false;
    }
    return true;
}

static void line(const char *data, size_t len) {
    craft_reply("hello, ");
    craft_out(data, len);
    craft_reply("\n");
}

int main(void) {
    static const craft_device_t device = {
        .name = "hello", .title = "Hello", .what = "Hardcraft hello, an STM32 to try",
        .command = command, .line = line,
        .help = "++blink [ms]  ++temp  ++vdd  ++pin PA5 [0|1|in|up|down]  ++watch [ms]\n",
    };
    craft_init(&device);
    adc_init();
    for (;;) {
        craft_poll();
        uint32_t now = craft_ms();
        if (blink_ms && now - blink_at >= blink_ms) {
            craft_led(!craft_led_state());
            blink_at = now;
        }
        if (watch_ms && now - watch_at >= watch_ms) {
            reply_tenths("temp ", temp_tenths(), "", watch_link);
            watch_at = now;
        }
    }
}
