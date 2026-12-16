// SPDX-License-Identifier: Apache-2.0
// The Pico's pins for common/hal.h: GP0 to GP28, as printed on the board. A Tiny 2040 brings out GP0 to GP7 and GP26 to
// GP29, and has its three LEDs, lit by a low pin, on GP18 (red), GP19 (green) and GP20 (blue).
#include "hal.h"

#include <stdlib.h>

#include "hardware/gpio.h"
#include "pico/stdlib.h"

int craft_pin(const char *name) {
    char *end;
    if (!name || name[0] != 'G' || name[1] != 'P' || name[2] < '0' || name[2] > '9') return -1;
    long n = strtol(name + 2, &end, 10);
    if (*end) return -1;
#ifdef TINY2040_NUM_IO_PINS
    return n <= 7 || (n >= 18 && n <= 20) || (n >= 26 && n <= 29) ? (int)n : -1;
#else
    return n > 28 || (n >= 23 && n <= 25) ? -1 : (int)n;    // 23 to 25: the board's own supply, radio and LED
#endif
}

void craft_pin_mode(int pin, int mode) {
    gpio_set_function((uint)pin, GPIO_FUNC_SIO);
    gpio_set_input_enabled((uint)pin, true);
    gpio_set_pulls((uint)pin, mode == CRAFT_PIN_UP, mode == CRAFT_PIN_DOWN);
    gpio_set_dir((uint)pin, mode == CRAFT_PIN_OUT);
}

void craft_pin_write(int pin, bool high) { gpio_put((uint)pin, high); }
bool craft_pin_read(int pin) { return gpio_get((uint)pin); }
void craft_wait_us(uint32_t us) { busy_wait_us(us); }
uint32_t craft_us(void) { return time_us_32(); }

static void edge(uint pin, uint32_t events) { (void)events; craft_hal_edge((int)pin); }

bool craft_hal_edges(int pin, int edges) {
    const uint32_t both = GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL;
    gpio_set_irq_enabled((uint)pin, both, false);
    if (!edges) return true;
    gpio_acknowledge_irq((uint)pin, both);
    gpio_set_irq_enabled_with_callback((uint)pin, (edges & CRAFT_RISING ? GPIO_IRQ_EDGE_RISE : 0)
                                                | (edges & CRAFT_FALLING ? GPIO_IRQ_EDGE_FALL : 0), true, edge);
    return true;
}
