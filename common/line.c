// SPDX-License-Identifier: Apache-2.0
// The line protocol, the same on every platform: lines from any link, the commands every adapter has, and the
// replies to the link a line came from. The platform (platform.h) brings the links and what is its own.
#include "line.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "id.h"
#include "log.h"
#include "platform.h"

static const craft_device_t *dev;
static craft_sink_t sink;       // replies go to the stream whose line is being handled
static bool trusted;

void craft_set_device(const craft_device_t *device) { dev = device; }
const craft_device_t *craft_device(void) { return dev; }
void craft_out(const void *p, size_t n) { sink(p, n); }
void craft_reply(const char *s) { craft_out(s, strlen(s)); }
bool craft_trusted(void) { return trusted; }

craft_link_t craft_link(void) { return (craft_link_t)sink; }
void craft_send(craft_link_t link, const char *text) { if (link) ((craft_sink_t)link)(text, strlen(text)); }

void craft_reply_int(int v) {
    char b[16];
    snprintf(b, sizeof b, "%d\n", v);
    craft_reply(b);
}

bool craft_is_cmd(const char *line, const char *name, const char **arg) {
    size_t n = strlen(name);
    if (strncmp(line, name, n) != 0 || (line[n] != 0 && line[n] != ' ')) return false;
    const char *a = line + n;
    while (*a == ' ') a++;
    *arg = *a ? a : NULL;
    return true;
}

static void command(const char *line) {
    const char *a;
    char b[ID_LINE_MAX];
    if (craft_is_cmd(line, "id", &a)) {
        id_line(b, sizeof b);
        craft_reply(b);
    } else if (craft_is_cmd(line, "ver", &a)) {
        snprintf(b, sizeof b, "%s, " CRAFT_FW " " CRAFT_VERSION CRAFT_FOR "\n", dev->what);
        craft_reply(b);
    } else if (craft_is_cmd(line, "fw", &a)) {
        fw_command(a, trusted, craft_reply);
    } else if (craft_is_cmd(line, "up", &a)) {
        snprintf(b, sizeof b, "%lu ms\n", (unsigned long)craft_ms());
        craft_reply(b);
    } else if (craft_is_cmd(line, "rst", &a)) {
        craft_platform_reboot();
    } else if (craft_is_cmd(line, "led", &a)) {
        if (a) craft_led(atoi(a) != 0); else craft_reply_int(craft_led_state());
#if CRAFT_LOG
    } else if (craft_is_cmd(line, "log", &a)) {
        craft_log_command(a, trusted);
#endif
    } else if (craft_is_cmd(line, "help", &a)) {
        craft_reply("++id (name on the network, serial number)  ++ver  ++fw (firmware update state)  ");
        craft_reply(craft_platform_help);
#if CRAFT_LOG
        craft_reply("++log [from | clear] (what happened, over restarts)  ");
#endif
        craft_reply("++led [0|1]  ++up (ms since the start)  ++rst  ++help\n");
        if (dev->help) craft_reply(dev->help);
    } else if (craft_platform_command(line, trusted)) {
    } else if (dev->command && dev->command(line)) {
    } else if (craft_is_cmd(line, "log", &a)) {
        craft_reply("no log on this board\n");
    } else {
        craft_reply("error: unknown command, ++help lists them\n");
    }
}

void craft_feed(craft_input_t *in, int c) {
    if (in->escape) {
        in->escape = false;
    } else if (c == 27) {
        in->escape = true;
        return;
    } else if (c == '\r' || c == '\n') {
        in->line[in->len] = 0;
        sink = in->sink;
        trusted = in->trusted;
        if (in->len >= 2 && in->line[0] == '+' && in->line[1] == '+') command(in->line + 2);
        else if (in->len && dev->line) dev->line(in->line, in->len);
        memset(in->line, 0, in->len);   // the line may have carried a password
        in->len = 0;
        return;
    }
    if (in->len < sizeof in->line - 1) in->line[in->len++] = (char)c;
}
