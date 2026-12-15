// SPDX-License-Identifier: Apache-2.0
// A program that only takes modules: everything it does beyond craftcore's own commands is loaded into its RAM while it
// runs (++insmod, ++rmmod, ++lsmod). After a restart it is empty again.
#include "mod.h"

static _Alignas(8) uint8_t ram[32 * 1024];

int main(void) {
    static const craft_device_t device = {
        .name = "modules", .title = "Modules", .what = "Hardcraft modules, a MAX32657 that takes modules",
        .command = craft_modules_command, .help = CRAFT_MODULES_HELP,
    };
    craft_init(&device);
    craft_modules_init(ram, sizeof ram, NULL, NULL);
    for (;;) {
        craft_poll();
        craft_modules_poll();
    }
}
