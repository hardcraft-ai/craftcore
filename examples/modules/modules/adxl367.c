// SPDX-License-Identifier: Apache-2.0
// adxl367: the ADXL367 accelerometer on I2C. Arguments: sda=PIN scl=PIN, and addr=53 (hex; the default).
//
//   ++accel     the acceleration along x, y and z, in thousandths of g
#include <stdio.h>
#include <stdlib.h>

#include "mod.h"

static int bus;
static uint8_t addr = 0x53;

static bool set(uint8_t reg, uint8_t v) { return craft_i2c(bus, addr, (uint8_t[]){ reg, v }, 2, NULL, 0); }

// ±2 g: 14 bits, a quarter of a thousandth of g each
bool accel_read(int mg[3]) {
    uint8_t reg = 0x0e, d[6];
    if (!craft_i2c(bus, addr, &reg, 1, d, sizeof d)) return false;
    for (int i = 0; i < 3; i++) mg[i] = (int16_t)(d[2 * i] << 8 | d[2 * i + 1]) / 16;
    return true;
}

static int init(const char *args) {
    char a[8];
    uint8_t reg = 0, id[3];
    bus = craft_i2c_open(craft_arg_pin(args, "sda"), craft_arg_pin(args, "scl"), 100000);
    if (bus < 0) return -4;                                             // no such pins, or somebody has them
    if (craft_arg(args, "addr", a, sizeof a)) addr = (uint8_t)strtoul(a, NULL, 16);
    if (!craft_i2c(bus, addr, &reg, 1, id, sizeof id)) return -1;         // nobody there
    if (id[0] != 0xad || id[1] != 0x1d || id[2] != 0xf7) return -2;     // somebody else
    return set(0x2d, 0x02) ? 0 : -3;                                    // measuring
}

static void done(void) { set(0x2d, 0x00); }                             // standby

static bool command(const char *line) {
    const char *a;
    char b[48];
    int v[3];
    if (!craft_is_cmd(line, "accel", &a)) return false;
    if (accel_read(v)) snprintf(b, sizeof b, "%d %d %d\n", v[0], v[1], v[2]);
    else snprintf(b, sizeof b, "error: the sensor does not answer\n");
    craft_reply(b);
    return true;
}

static const craft_sym_t exports[] = { CRAFT_SYM(accel_read), {0} };
CRAFT_MODULE(adxl367, "0.2.0", .init = init, .exit = done, .command = command, .exports = exports,
             .help = "++accel (x y z in mg)\n")
