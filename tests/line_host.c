// SPDX-License-Identifier: Apache-2.0
// The line protocol on a desk: bytes from standard input, replies to standard output. The same test device as
// rust/craftcore/examples/host.rs, which does this with the Rust craftcore: run.sh feeds both the same bytes and
// compares what they answer.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "line.h"
#include "platform.h"

static bool led;
void craft_led(bool on) { led = on; }
bool craft_led_state(void) { return led; }
uint32_t craft_ms(void) { return 4000000123u; }   // past 2^31: the reply must not turn negative

size_t craft_platform_uid(uint8_t *out, size_t max) {
    static const uint8_t uid[8] = { 0xE6, 0x61, 0x38, 0x52, 0x83, 0x4B, 0x2D, 0x0F };
    (void)max;
    memcpy(out, uid, sizeof uid);
    return sizeof uid;
}
void craft_platform_reboot(void) { fputs("[restart]\n", stdout); }
const char craft_platform_help[] = "++plat [x]  ";
bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
    char b[600];
    if (!craft_is_cmd(line, "plat", &a)) return false;
    snprintf(b, sizeof b, "plat %s %d\n", a ? a : "-", trusted);
    craft_reply(b);
    return true;
}
void fw_command(const char *args, bool trusted, void (*reply)(const char *)) {
    char b[600];
    snprintf(b, sizeof b, "fw %s %d\n", args ? args : "-", trusted);
    reply(b);
}

static bool command(const char *line) {
    const char *a;
    char b[600];
    if (craft_is_cmd(line, "echo", &a)) {
        snprintf(b, sizeof b, "[%s]\n", a ? a : "");
        craft_reply(b);
    } else if (craft_is_cmd(line, "num", &a)) {
        craft_reply_int(atoi(a ? a : ""));
    } else {
        return false;
    }
    return true;
}
static void line(const char *data, size_t len) {
    char b[32];
    snprintf(b, sizeof b, "line %zu: ", len);
    craft_reply(b);
    craft_out(data, len);
    craft_reply("\n");
}
static void out(const void *data, size_t n) { fwrite(data, 1, n, stdout); }

int main(void) {
    static const craft_device_t dev = { .name = "desk", .title = "Desk", .what = "Desk test device",
                                        .command = command, .line = line, .help = "++echo TEXT  ++num N\n" };
    static craft_input_t in = { .sink = out, .trusted = true };
    craft_set_device(&dev);
    for (int c; (c = getchar()) != EOF;) craft_feed(&in, c);
    return 0;
}
