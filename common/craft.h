// SPDX-License-Identifier: Apache-2.0
// craftcore: what every Hardcraft adapter has in common, on a Raspberry Pi Pico (fw-pico) or an STM32 (fw-stm32). The
// same line protocol on USB serial, and on a board with a radio a TCP socket and Bluetooth LE; a name of its own;
// Wi-Fi settings; firmware update. A device supplies its name and two handlers, calls craft_init() once and
// craft_poll() from its main loop.
//
// Lines starting with "++" are commands. craftcore answers ++id, ++ver, ++fw, ++led, ++rst and ++help itself, and the
// platform's own (++wifi on a Pico, ++dfu on an STM32), and hands every other command, and every line that is not a
// command, to the device.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *name;       // lower case, for names on the network: "buscraft" gives buscraft-xxxxxx
    const char *title;      // for the Bluetooth name, at most 8 characters: "BusCraft" gives BusCraft-xxxxxx
    const char *what;       // the first words of the ++ver line: "BusCraft GPIB adapter"
    const char *service;    // DNS-SD service type announced for the TCP socket, e.g. "_scpi-raw"; NULL for none
    // A command craftcore does not know, without its "++". Return false if the device does not know it either.
    bool (*command)(const char *line);
    // A line that is not a command: its bytes (ESC already resolved) and their number.
    void (*line)(const char *data, size_t len);
    const char *help;       // the device's own commands for ++help: text ending in "\n"
} craft_device_t;

// The start of a program, the same on every chip: CRAFT_MAIN { craft_init(&device); for (;;) craft_poll(); }
// ESP-IDF calls app_main(), the others main().
#ifdef ESP_PLATFORM
#define CRAFT_MAIN void app_main(void)
#else
#define CRAFT_MAIN int main(void)
#endif

void craft_init(const craft_device_t *device);
void craft_poll(void);
const craft_device_t *craft_device(void);

// For the handlers: answer on the link the current line came from.
void craft_out(const void *data, size_t n);
void craft_reply(const char *text);
void craft_reply_int(int value);
// True if the current line came over USB or over a paired Bluetooth link. The TCP socket is not trusted: anyone on
// the network can open it, so nothing that changes the adapter itself is accepted there.
bool craft_trusted(void);
// The link the current line came from, to answer on later, outside a handler: a stream of readings the host asked
// for, a result that takes time. craft_send() on a link that has gone away does nothing.
typedef const void *craft_link_t;
craft_link_t craft_link(void);
void craft_send(craft_link_t link, const char *text);
// The board's own LED (++led): on a Pico W through the radio chip, on a Pico or an STM32 board at its LED pin;
// nothing on a board without one.
void craft_led(bool on);
bool craft_led_state(void);

// The board the program was built for, as in ++id: "pico_w". Empty when the build did not say
const char *craft_board(void);
// Milliseconds since the start (wraps after 49 days: compare differences, not times)
uint32_t craft_ms(void);
// Does `line` start with the word `name`? *arg is set to what follows it, or NULL.
bool craft_is_cmd(const char *line, const char *name, const char **arg);
