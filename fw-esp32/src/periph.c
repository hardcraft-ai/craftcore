// SPDX-License-Identifier: Apache-2.0
// The ESP32's parts for common/hal.h: a timer, the ADCs, PWM (LEDC), UART1 and 2, SPI2 and 3. The UARTs, SPIs and PWM reach
// any pin.
#include <string.h>

#include "driver/gptimer.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "driver/uart.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_intr_alloc.h"
#include "hal.h"
#include "hal/uart_ll.h"
#include "modes.h"
#include "soc/soc_caps.h"
#include "soc/uart_periph.h"
#if SOC_TEMP_SENSOR_SUPPORTED
#include "driver/temperature_sensor.h"
#endif

// ---- the temperature: an ESP32 has no sensor, the later chips have

#if SOC_TEMP_SENSOR_SUPPORTED
bool craft_temperature(int *tenths) {
    static temperature_sensor_handle_t t;
    float c;
    if (!t) {
        temperature_sensor_config_t k = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
        if (temperature_sensor_install(&k, &t) != ESP_OK) { t = NULL; return false; }
        temperature_sensor_enable(t);
    }
    if (temperature_sensor_get_celsius(t, &c) != ESP_OK) return false;
    *tenths = (int)(c * 10);
    return true;
}
#endif

// ---- the alarm of the timers

static bool alarmed(gptimer_handle_t t, const gptimer_alarm_event_data_t *e, void *arg) {
    (void)t; (void)e; (void)arg;
    craft_hal_alarmed();
    return false;
}

void craft_hal_alarm(uint32_t us) {
    static gptimer_handle_t t;
    uint64_t now;
    if (!t) {
        gptimer_config_t c = { .clk_src = GPTIMER_CLK_SRC_DEFAULT, .direction = GPTIMER_COUNT_UP, .resolution_hz = 1000000 };
        gptimer_event_callbacks_t cb = { .on_alarm = alarmed };
        if (gptimer_new_timer(&c, &t) != ESP_OK) return;
        gptimer_register_event_callbacks(t, &cb, NULL);
        gptimer_enable(t);
        gptimer_start(t);
    }
    gptimer_get_raw_count(t, &now);
    gptimer_alarm_config_t a = { .alarm_count = now + us };
    gptimer_set_alarm_action(t, &a);
}

// ---- analog, against the chip's own calibration

int craft_hal_adc(int pin) {
    static adc_oneshot_unit_handle_t unit[2];
    adc_unit_t u;
    adc_channel_t ch;
    if (adc_oneshot_io_to_channel(pin, &u, &ch) != ESP_OK) return -1;
    if (!unit[u]) {
        adc_oneshot_unit_init_cfg_t c = { .unit_id = u };
        if (adc_oneshot_new_unit(&c, &unit[u]) != ESP_OK) { unit[u] = NULL; return -1; }
    }
    adc_oneshot_chan_cfg_t c = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT };
    if (adc_oneshot_config_channel(unit[u], ch, &c) != ESP_OK) return -1;
    craft_pin_mode(pin, hal_mode[pin]);                 // the pull or the level it had
    adc_cali_handle_t cal = NULL;
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t k = { .unit_id = u, .chan = ch, .atten = c.atten, .bitwidth = c.bitwidth };
    if (adc_cali_create_scheme_curve_fitting(&k, &cal) != ESP_OK) return -1;
#else
    adc_cali_line_fitting_config_t k = { .unit_id = u, .atten = c.atten, .bitwidth = c.bitwidth };
    if (adc_cali_create_scheme_line_fitting(&k, &cal) != ESP_OK) return -1;
#endif
    int sum = 0, raw, mv = -1;
    bool ok = true;
    craft_wait_us(50);
    for (int i = 0; i < 16 && ok; i++) { ok = adc_oneshot_read(unit[u], ch, &raw) == ESP_OK; sum += raw; }
    if (ok) adc_cali_raw_to_voltage(cal, sum / 16, &mv);
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_delete_scheme_curve_fitting(cal);
#else
    adc_cali_delete_scheme_line_fitting(cal);
#endif
    return mv;
}

// ---- PWM: eight pins at four frequencies

static struct { uint32_t hz; uint8_t bits, users; } tim[LEDC_TIMER_MAX];
static struct { int8_t pin, tim; } chan[LEDC_CHANNEL_MAX];              // pin + 1; 0: free

static void pwm_off(int c) {
    ledc_stop(LEDC_LOW_SPEED_MODE, (ledc_channel_t)c, 0);
    if (!--tim[chan[c].tim].users) tim[chan[c].tim].hz = 0;
    chan[c].pin = 0;
}

bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty) {
    int c = -1, t = -1;
    for (int i = 0; i < LEDC_CHANNEL_MAX; i++) if (chan[i].pin == pin + 1) c = i;
    if (c >= 0 && tim[chan[c].tim].hz != hz) { pwm_off(c); c = -1; craft_pin_mode(pin, hal_mode[pin]); }
    if (!hz) return true;
    if (c < 0) {
        for (int i = LEDC_CHANNEL_MAX - 1; i >= 0; i--) if (!chan[i].pin) c = i;
        for (int i = LEDC_TIMER_MAX - 1; i >= 0; i--) if (!tim[i].users) t = i;
        for (int i = 0; i < LEDC_TIMER_MAX; i++) if (tim[i].users && tim[i].hz == hz) t = i;
        if (c < 0 || t < 0) return false;
        if (!tim[t].users) {
            uint32_t bits = 0;                          // as fine as the 80 MHz clock gives, up to 13 bits: at the
                                                        // timer's full 14 a duty of 100 % would wrap to 0
            while (bits < 13 && (80000000u / hz) >> (bits + 1)) bits++;
            if (!bits) return false;
            ledc_timer_config_t k = { .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = (ledc_timer_bit_t)bits,
                                      .timer_num = (ledc_timer_t)t, .freq_hz = hz, .clk_cfg = LEDC_AUTO_CLK };
            if (ledc_timer_config(&k) != ESP_OK) return false;
            tim[t].hz = hz;
            tim[t].bits = (uint8_t)bits;
        }
        tim[t].users++;
        chan[c].pin = (int8_t)(pin + 1);
        chan[c].tim = (int8_t)t;
        ledc_channel_config_t k = { .gpio_num = pin, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = (ledc_channel_t)c,
                                    .timer_sel = (ledc_timer_t)t };
        if (ledc_channel_config(&k) != ESP_OK) { pwm_off(c); return false; }
        gpio_input_enable((gpio_num_t)pin);             // its level can still be read
    }
    uint32_t top = 1u << tim[chan[c].tim].bits;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)c, (uint32_t)((uint64_t)top * duty / 65535));
    ledc_update_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)c);
    return true;
}

// ---- UART1 and 2

static intr_handle_t uart_intr[CRAFT_UARTS];        // UART1 on, UART0 being the chip's own

static void uart_in(void *arg) {
    const int u = (int)(intptr_t)arg;
    uart_dev_t *hw = UART_LL_GET_HW(u + 1);
    uint8_t b[16];
    uart_ll_clr_intsts_mask(hw, uart_ll_get_intsts_mask(hw));
    for (uint32_t n; (n = uart_ll_get_rxfifo_len(hw)) != 0; ) {
        if (n > sizeof b) n = sizeof b;
        uart_ll_read_rxfifo(hw, b, n);
        for (uint32_t i = 0; i < n; i++) craft_hal_uart_in(u, b[i]);
    }
}

int craft_hal_uart_open(int tx, int rx, uint32_t baud) {
    int u = -1;
    for (int i = CRAFT_UARTS - 1; i >= 0; i--) if (!uart_intr[i]) u = i;
    if (u < 0) return -1;
    const uart_port_t n = (uart_port_t)(u + 1);
    uart_dev_t *hw = UART_LL_GET_HW(u + 1);
    uart_config_t c = { .baud_rate = (int)baud, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
                        .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT };
    if (uart_param_config(n, &c) != ESP_OK || uart_set_pin(n, tx, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) return -1;
    uart_ll_disable_intr_mask(hw, UART_LL_INTR_MASK);
    uart_ll_rxfifo_rst(hw);
    uart_ll_set_rxfifo_full_thr(hw, 32);
    uart_ll_set_rx_tout(hw, 20);                        // in bits: two characters of silence
    uart_ll_clr_intsts_mask(hw, UART_LL_INTR_MASK);
    if (esp_intr_alloc(uart_periph_signal[u + 1].irq, 0, uart_in, (void *)(intptr_t)u, &uart_intr[u]) != ESP_OK) {
        uart_intr[u] = NULL;
        return -1;
    }
    if (rx >= 0) uart_ll_ena_intr_mask(hw, UART_INTR_RXFIFO_FULL | UART_INTR_RXFIFO_TOUT);
    return u;
}

void craft_hal_uart_close(int u) {
    uart_dev_t *hw = UART_LL_GET_HW(u + 1);
    uart_ll_disable_intr_mask(hw, UART_LL_INTR_MASK);
    esp_intr_free(uart_intr[u]);
    uart_intr[u] = NULL;
    while (!uart_ll_is_tx_idle(hw)) {}
}

void craft_hal_uart_out(int u, uint8_t c) {
    uart_dev_t *hw = UART_LL_GET_HW(u + 1);
    while (!uart_ll_get_txfifo_len(hw)) {}
    uart_ll_write_txfifo(hw, &c, 1);
}

// ---- SPI2 and 3: the driver's device is the mode and clock, made anew when they change

static struct { spi_device_handle_t dev; uint32_t hz; int mode; bool used; } spi[2];

int craft_hal_spi_open(int sck, int mosi, int miso) {
    int p = !spi[0].used ? 0 : !spi[1].used ? 1 : -1;
    if (p < 0) return -1;
    spi_bus_config_t c = { .mosi_io_num = mosi, .miso_io_num = miso, .sclk_io_num = sck, .quadwp_io_num = -1,
                           .quadhd_io_num = -1, .max_transfer_sz = 64 };
    if (spi_bus_initialize((spi_host_device_t)(SPI2_HOST + p), &c, SPI_DMA_DISABLED) != ESP_OK) return -1;
    spi[p].used = true;
    return p;
}

void craft_hal_spi_close(int p) {
    if (spi[p].dev) spi_bus_remove_device(spi[p].dev);
    spi_bus_free((spi_host_device_t)(SPI2_HOST + p));
    memset(&spi[p], 0, sizeof spi[p]);
}

void craft_hal_spi_set(int p, int mode, uint32_t hz) {
    if (spi[p].dev && spi[p].hz == hz && spi[p].mode == mode) return;
    if (spi[p].dev) spi_bus_remove_device(spi[p].dev);
    spi[p].dev = NULL;
    spi_device_interface_config_t c = { .mode = (uint8_t)mode, .clock_speed_hz = (int)(hz > 40000000 ? 40000000 : hz),
                                        .spics_io_num = -1, .queue_size = 1 };
    if (spi_bus_add_device((spi_host_device_t)(SPI2_HOST + p), &c, &spi[p].dev) != ESP_OK) spi[p].dev = NULL;
    spi[p].hz = hz;
    spi[p].mode = mode;
    // The clock takes its idle level with the first transfer of a mode: one without a device selected
    if (spi[p].dev) { spi_transaction_t t = { .length = 8, .flags = SPI_TRANS_USE_TXDATA }; spi_device_polling_transmit(spi[p].dev, &t); }
}

void craft_hal_spi(int p, const uint8_t *tx, uint8_t *rx, size_t n) {
    uint32_t out[16], in[16];                           // the 64 bytes the part holds
    while (n && spi[p].dev) {
        size_t k = n < 64 ? n : 64;
        if (tx) memcpy(out, tx, k); else memset(out, 0, k);
        spi_transaction_t t = { .length = k * 8, .tx_buffer = out, .rx_buffer = rx ? in : NULL };
        spi_device_polling_transmit(spi[p].dev, &t);
        if (rx) memcpy(rx, in, k);
        if (tx) tx += k;
        if (rx) rx += k;
        n -= k;
    }
}
