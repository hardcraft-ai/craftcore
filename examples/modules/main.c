// SPDX-License-Identifier: Apache-2.0
// A program that takes modules, for any board: what it does beyond craftcore's own commands is loaded into its RAM
// while it runs (++insmod, ++rmmod, ++lsmod). After a restart it is as it was. With MODULES_BUILTIN the module "pins" is
// compiled in, for a chip with too little RAM for loading much.
#include "mod.h"

#ifndef MODULES_RAM
#define MODULES_RAM 16384
#endif

static _Alignas(8) uint8_t ram[MODULES_RAM];

#ifdef MODULES_BUILTIN
extern const craft_module_t craft_module_pins;
static const craft_module_t *const builtin[] = { &craft_module_pins, NULL };
#else
#define builtin NULL
#endif

int main(void) {
    static const craft_device_t device = {
        .name = "modules", .title = "Modules", .what = "Hardcraft modules, a board that takes modules",
        .command = craft_modules_command, .help = CRAFT_MODULES_HELP,
    };
    craft_init(&device);
    craft_modules_init(ram, sizeof ram, NULL, builtin);
    for (;;) {
        craft_poll();
        craft_modules_poll();
    }
}
