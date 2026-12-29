// SPDX-License-Identifier: Apache-2.0
// The Pico's parts for common/hal.h: an alarm of the timer, the ADC, PWM, both UARTs and both SPIs
#include "hardware/adc.h"
#include "hardware/clocks.h"
#include "hardware/irq.h"
#include "hardware/pwm.h"
#include "hardware/spi.h"
#include "hardware/timer.h"
#include "hardware/uart.h"
#include "pico/stdlib.h"

#include "hal.h"

static void alarmed(uint n) { (void)n; craft_hal_alarmed(); }

void craft_hal_alarm(uint32_t us) {
    static int alarm = -1;
    if (alarm < 0) {
        alarm = hardware_alarm_claim_unused(true);
        hardware_alarm_set_callback((uint)alarm, alarmed);
    }
    if (hardware_alarm_set_target((uint)alarm, delayed_by_us(get_absolute_time(), us)))
        hardware_alarm_force_irq((uint)alarm);          // it went by meanwhile
}

static uint32_t adc_sum(uint input) {                   // 16 readings: 65536 is the 3.3 V supply
    static bool ready;
    uint32_t sum = 0;
    if (!ready) { adc_init(); ready = true; }
    adc_set_temp_sensor_enabled(input == ADC_TEMPERATURE_CHANNEL_NUM);
    adc_select_input(input);
    for (int i = 0; i < 16; i++) sum += adc_read();
    return sum;
}

int craft_hal_adc(int pin) {                            // GP26 to GP28 (a Tiny 2040 also GP29)
    return pin < 26 ? -1 : (int)(adc_sum((uint)pin - 26) * 3300 / 65536);
}

bool craft_temperature(int *tenths) {                   // the datasheets' formula: 0.706 V at 27 C, 1.721 mV less a degree
    const int uv = (int)((uint64_t)adc_sum(ADC_TEMPERATURE_CHANNEL_NUM) * 3300000 / 65536);
    *tenths = 270 - (uv - 706000) * 10 / 1721;
    return true;
}

bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty) {       // two pins a timer: GP0 and 1, GP2 and 3 ...
    uint slice = pwm_gpio_to_slice_num((uint)pin);
    if (!hz) { pwm_set_gpio_level((uint)pin, 0); return true; }
    uint32_t all = clock_get_hz(clk_sys) / hz, div = all / 65535 + 1, top = all / div;
    if (div > 255 || top < 2) return false;
    pwm_set_clkdiv_int_frac(slice, (uint8_t)div, 0);
    pwm_set_wrap(slice, (uint16_t)(top - 1));
    pwm_set_gpio_level((uint)pin, (uint16_t)((uint64_t)top * duty / 65535));
    pwm_set_enabled(slice, true);
    gpio_set_function((uint)pin, GPIO_FUNC_PWM);
    return true;
}

// ---- the UARTs: 0 on GP0, 12, 16 (TX) and the next pin (RX), 1 on GP4, 8, 20

static uart_inst_t *const uarts[2] = { uart0, uart1 };
static void uart_in(int u) { while (uart_is_readable(uarts[u])) craft_hal_uart_in(u, (uint8_t)uart_getc(uarts[u])); }
static void uart0_in(void) { uart_in(0); }
static void uart1_in(void) { uart_in(1); }

int craft_hal_uart_open(int tx, int rx, uint32_t baud) {
    static bool handler[2];
    int u = ((tx >= 0 ? tx : rx) + 4) / 8 % 2;
    if ((tx >= 0 && tx % 4 != 0) || (rx >= 0 && (rx % 4 != 1 || (rx + 4) / 8 % 2 != u))) return -1;
    if (uart_is_enabled(uarts[u])) return -1;
    uint irq = u ? UART1_IRQ : UART0_IRQ;
    uart_init(uarts[u], baud);
    if (tx >= 0) gpio_set_function((uint)tx, GPIO_FUNC_UART);
    if (rx >= 0) gpio_set_function((uint)rx, GPIO_FUNC_UART);
    if (!handler[u]) { irq_set_exclusive_handler(irq, u ? uart1_in : uart0_in); handler[u] = true; }
    irq_set_enabled(irq, true);
    uart_set_irq_enables(uarts[u], rx >= 0, false);
    return u;
}
void craft_hal_uart_close(int u) {
    irq_set_enabled(u ? UART1_IRQ : UART0_IRQ, false);
    uart_tx_wait_blocking(uarts[u]);
    uart_deinit(uarts[u]);
}
void craft_hal_uart_out(int u, uint8_t c) { uart_putc_raw(uarts[u], (char)c); }

// ---- the SPIs: clock GP2, 6, 18, 22 for 0 and GP10, 14, 26 for 1, out (MOSI) a pin after one of them, in (MISO) two
// pins before one

static spi_inst_t *const spis[2] = { spi0, spi1 };
static struct { uint32_t hz; int mode; bool used; } set[2];

int craft_hal_spi_open(int sck, int mosi, int miso) {
    int p = sck / 8 % 2;
    if (sck % 4 != 2 || (mosi >= 0 && (mosi % 4 != 3 || mosi / 8 % 2 != p))
        || (miso >= 0 && (miso % 4 != 0 || miso / 8 % 2 != p)) || set[p].used) return -1;
    spi_init(spis[p], 1000000);
    set[p].hz = 0;
    set[p].mode = -1;
    set[p].used = true;
    craft_hal_spi_set(p, 0, 1000000);
    gpio_set_function((uint)sck, GPIO_FUNC_SPI);
    if (mosi >= 0) gpio_set_function((uint)mosi, GPIO_FUNC_SPI);
    if (miso >= 0) gpio_set_function((uint)miso, GPIO_FUNC_SPI);
    return p;
}
void craft_hal_spi_close(int p) { spi_deinit(spis[p]); set[p].used = false; }
void craft_hal_spi_set(int p, int mode, uint32_t hz) {
    if (hz != set[p].hz) spi_set_baudrate(spis[p], hz);
    if (mode != set[p].mode) spi_set_format(spis[p], 8, mode & 2 ? SPI_CPOL_1 : SPI_CPOL_0,
                                            mode & 1 ? SPI_CPHA_1 : SPI_CPHA_0, SPI_MSB_FIRST);
    set[p].hz = hz;
    set[p].mode = mode;
}
void craft_hal_spi(int p, const uint8_t *tx, uint8_t *rx, size_t n) {
    if (tx && rx) spi_write_read_blocking(spis[p], tx, rx, n);
    else if (tx) spi_write_blocking(spis[p], tx, n);
    else if (rx) spi_read_blocking(spis[p], 0, rx, n);
}
