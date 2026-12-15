// SPDX-License-Identifier: Apache-2.0
// Loadable modules, after Linux's insmod and rmmod: a driver or an application is compiled on its own, loaded into RAM
// while the program (here the kernel) runs, and taken out again.
//
// A module is C like any other. It ends in a description of itself:
//
//     static int start(const char *args) { … return 0; }      // not 0: the module is not kept
//     static const craft_sym_t exports[] = { CRAFT_SYM(sht40_read), {0} };
//     CRAFT_MODULE(sht40, "0.1.0", .init = start, .exit = stop, .command = command, .exports = exports)
//
// It calls the kernel's functions, and those that other modules export, by their names: they are found when it is
// loaded (functions only, no variables). A module whose functions are used by another cannot be taken out before it.
// What the board decides (pins, addresses) is not in the module; it comes as arguments: ++insmod … sda=P0.0.
//
// Where the chip has a store (store.h), several versions of a module are kept beside each other, each by a label: its
// version number, or "factory", "dev"; ++loadmod only puts a file there. Of each name one is in use: the one
// ++insmod NAME [LABEL] took last. An application is a module too: ++start NAME [LABEL] takes one into use and ++stop takes
// it out, while the program and the drivers stay, so that everything under it can be changed.
//
// The same source can be compiled into the program instead, for a chip with little RAM: then it is craft_module_sht40,
// for the list given to craft_modules_init().
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "craft.h"
#include "hal.h"

#define CRAFT_MOD_ABI 1     // of craft_module_t and the file's header; a change of either counts it up

typedef struct { const char *name; void *fn; } craft_sym_t;
#define CRAFT_SYM(f) { #f, (void *)(f) }

typedef struct {
    const char *name, *version;
    int (*init)(const char *args);          // args: what followed the size in ++insmod, or ""
    void (*exit)(void);                     // stops what init started: nothing may call the module after it
    bool (*command)(const char *line);      // like craft_device_t's: false for a command that is not the module's
    void (*poll)(void);                     // from the main loop, all the time: returns soon
    const char *help;                       // its commands for ++help, ending in "\n"
    const craft_sym_t *exports;             // what it offers other modules, ended by {0}
} craft_module_t;

#ifdef CRAFT_LOADABLE
#define CRAFT_MODULE(id, ver, ...) const craft_module_t craft_module = { .name = #id, .version = ver, __VA_ARGS__ };
#else
#define CRAFT_MODULE(id, ver, ...) const craft_module_t craft_module_##id = { .name = #id, .version = ver, __VA_ARGS__ };
#endif

// An argument "key=value" among args: its value into out, true if it is there
bool craft_arg(const char *args, const char *key, char *out, size_t n);
int craft_arg_pin(const char *args, const char *key);       // the pin it names, as craft_pin(); -1 without it

// pwr=PIN: a part that draws little (a few milliamps) fed by a pin: takes it, sets it high and waits for the part to wake.
// True without the argument too; false if the pin is not to be had
bool craft_arg_power(const char *args);
int craft_arg_i2c(const char *args, uint32_t hz);           // pwr= as above, then the bus of sda= and scl=; -1 as craft_i2c_open()

// ---- for the program that takes modules

// ram: where modules go, aligned to 8 bytes. symbols: functions the program offers beyond craftcore's own, ended by
// {0}, or NULL. builtin: modules compiled in, ended by NULL, or NULL; they are started here.
void craft_modules_init(void *ram, size_t size, const craft_sym_t *symbols, const craft_module_t *const *builtin);
// From the device's command handler: the commands below, and the modules' own
bool craft_modules_command(const char *line);
void craft_modules_poll(void);
#define CRAFT_MODULES_HELP \
    "++lsmod  ++rmmod NAME  ++modhelp  ++insmod SIZE [key=value …] (tools/mod/insmod.py sends it)\n" \
    "++store  ++loadmod SIZE [LABEL]  ++delmod NAME LABEL  ++insmod NAME [LABEL] [key=value …]: from the store\n" \
    "++start NAME [LABEL] [key=value …]: the app, from the store  ++stop\n"
