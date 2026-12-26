// SPDX-License-Identifier: Apache-2.0
// hello: an nRF52 board to try craftcore with (an nRF52840 board, Nordic's nRF52 DK with its nRF52832, or the
// application core of the nRF5340 DK, which has no temperature sensor of its own: ++watch gives the supply there).
// Everything craftcore gives (++id, ++ver, ++led, and ++uf2 where the board has the bootloader), and a
// few commands of its own that need nothing wired to the board:
//
//   ++blink [ms]        blink the LED every ms milliseconds; 0 stops
//   ++temp              the chip's own temperature, in degrees Celsius
//   ++vdd               the supply voltage, measured against the chip's own reference
//   ++pin P0.13 [0|1|in|up|down]   set a pin high or low, or make it an input (with a pull-up or pull-down); alone: read it
//   ++watch [ms]        a line with the temperature every ms milliseconds, until ++watch 0
//   ++note [N [COUNT]]  an event into the log of what happened (++log), COUNT of them numbered from N
//
// Any other line is answered with "hello, " and the line.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "log.h"
#include "nrf.h"
#ifdef NRF5340_XXAA_APPLICATION
#include "nrfx_config.h"                // the plain peripheral names for the secure ones
#endif
#if CRAFT_BLE
#include "nrf_sdm.h"
#include "nrf_soc.h"
#endif

static uint32_t blink_ms, watch_ms, blink_at, watch_at;
static craft_link_t watch_link;

// Temperature in tenths of a degree: the TEMP peripheral measures in quarters. With Bluetooth on, the SoftDevice owns
// TEMP and reads it for the program.
#ifdef NRF_TEMP
#define HAS_TEMP 1
static int temp_tenths(void) {
#if CRAFT_BLE
    uint8_t on = 0;
    int32_t sd_q;
    sd_softdevice_is_enabled(&on);
    if (on && sd_temp_get(&sd_q) == NRF_SUCCESS) return sd_q * 10 / 4;
#endif
    NRF_TEMP->EVENTS_DATARDY = 0;
    NRF_TEMP->TASKS_START = 1;
    while (!NRF_TEMP->EVENTS_DATARDY) {}
    NRF_TEMP->EVENTS_DATARDY = 0;
    int32_t q = (int32_t)NRF_TEMP->TEMP;
    NRF_TEMP->TASKS_STOP = 1;
    return q * 10 / 4;
}
#else
#define HAS_TEMP 0
#endif

// Supply in millivolts: the ADC reads VDD at a gain of 1/6 against its 0.6 V reference, so 3.6 V is full scale
static int vdd_mv(void) {
    static volatile int16_t result;
    NRF_SAADC->RESOLUTION = SAADC_RESOLUTION_VAL_12bit;
    NRF_SAADC->CH[0].PSELP = SAADC_CH_PSELP_PSELP_VDD;
    NRF_SAADC->CH[0].CONFIG = SAADC_CH_CONFIG_GAIN_Gain1_6 << SAADC_CH_CONFIG_GAIN_Pos |
                              SAADC_CH_CONFIG_REFSEL_Internal << SAADC_CH_CONFIG_REFSEL_Pos |
                              SAADC_CH_CONFIG_TACQ_10us << SAADC_CH_CONFIG_TACQ_Pos;
    NRF_SAADC->RESULT.PTR = (uint32_t)&result;
    NRF_SAADC->RESULT.MAXCNT = 1;
    NRF_SAADC->ENABLE = 1;
    NRF_SAADC->EVENTS_CALIBRATEDONE = 0;
    NRF_SAADC->TASKS_CALIBRATEOFFSET = 1;
    while (!NRF_SAADC->EVENTS_CALIBRATEDONE) {}
    NRF_SAADC->EVENTS_STOPPED = 0;          // the calibration leaves the ADC busy until it is stopped (nRF52832)
    NRF_SAADC->TASKS_STOP = 1;
    while (!NRF_SAADC->EVENTS_STOPPED) {}
    NRF_SAADC->EVENTS_STARTED = NRF_SAADC->EVENTS_END = 0;
    NRF_SAADC->TASKS_START = 1;
    while (!NRF_SAADC->EVENTS_STARTED) {}
    NRF_SAADC->TASKS_SAMPLE = 1;
    while (!NRF_SAADC->EVENTS_END) {}
    NRF_SAADC->ENABLE = 0;
    int raw = result < 0 ? 0 : result;
    return raw * 3600 / 4096;
}

static void __attribute__((unused)) reply_tenths(const char *prefix, int v, const char *unit, craft_link_t to) {
    char b[48];
    snprintf(b, sizeof b, "%s%s%d.%d%s\n", prefix, v < 0 ? "-" : "", abs(v) / 10, abs(v) % 10, unit);
    if (to) craft_send(to, b); else craft_reply(b);
}

// ---- pins by name: P0.0..P0.31, and P1.0..P1.15 on a chip that has the second port (the nRF52840)

#ifdef NRF_P1
#define PORTS 2
#define RESET_PIN 18                    // nRF52840
#else
#define PORTS 1
#define NRF_P1 NRF_P0
#define RESET_PIN 21                    // nRF52832
#endif

static bool pin(const char *a) {
    const char *usage = "error: ++pin P0.13 [0|1|in|up|down]\n";
    if (!a || a[0] != 'P' || a[1] < '0' || a[1] >= '0' + PORTS || a[2] != '.') { craft_reply(usage); return true; }
    int port = a[1] - '0';
    char *end;
    long n = strtol(a + 3, &end, 10);
    if (end == a + 3 || n < 0 || n > (port ? 15 : 31)) { craft_reply(usage); return true; }
    while (*end == ' ') end++;
    if (port == 0 && n == RESET_PIN && *end) { craft_reply("error: that is the reset pin; read it only\n"); return true; }
    NRF_GPIO_Type *g = port ? NRF_P1 : NRF_P0;
    const uint32_t in = GPIO_PIN_CNF_DIR_Input << GPIO_PIN_CNF_DIR_Pos | GPIO_PIN_CNF_INPUT_Connect << GPIO_PIN_CNF_INPUT_Pos;
    if (!strcmp(end, "1") || !strcmp(end, "0")) {
        if (end[0] == '1') g->OUTSET = 1u << n; else g->OUTCLR = 1u << n;
        g->PIN_CNF[n] = GPIO_PIN_CNF_DIR_Output << GPIO_PIN_CNF_DIR_Pos | GPIO_PIN_CNF_INPUT_Connect << GPIO_PIN_CNF_INPUT_Pos;
    } else if (!strcmp(end, "in") || !strcmp(end, "up") || !strcmp(end, "down")) {
        uint32_t pull = end[0] == 'u' ? GPIO_PIN_CNF_PULL_Pullup : end[0] == 'd' ? GPIO_PIN_CNF_PULL_Pulldown : GPIO_PIN_CNF_PULL_Disabled;
        g->PIN_CNF[n] = in | pull << GPIO_PIN_CNF_PULL_Pos;
    } else if (*end) {
        craft_reply(usage);
        return true;
    } else if (!(g->PIN_CNF[n] & GPIO_PIN_CNF_DIR_Msk)) {
        g->PIN_CNF[n] = (g->PIN_CNF[n] & GPIO_PIN_CNF_PULL_Msk) | in;   // an input reads only once connected
    }
    char b[24];
    snprintf(b, sizeof b, "P%d.%ld %d\n", port, n, (int)((g->IN >> n) & 1));
    craft_reply(b);
    return true;
}

#if CRAFT_LOG
// ++note: events of hello's own, one a turn of the main loop
static const char *const events[] = { "note", NULL };
static uint32_t note_at, note_left;
static void note_poll(void) {
    if (!note_left) return;
    note_left--;
    craft_log(CRAFT_LOG_OWN, note_at, ~note_at);
    note_at++;
}
#endif

#if CRAFT_LOG
#define NOTE_HELP "  ++note [N [COUNT]]"
#else
#define NOTE_HELP ""
#endif

static bool command(const char *line) {
    const char *a;
    if (craft_is_cmd(line, "blink", &a)) {
        blink_ms = a ? (uint32_t)atoi(a) : 250;
        blink_at = craft_ms();
        if (!blink_ms) craft_led(false);
        craft_reply_int((int)blink_ms);
    } else if (craft_is_cmd(line, "temp", &a)) {
#if HAS_TEMP
        reply_tenths("", temp_tenths(), "", 0);
#else
        craft_reply("error: no temperature sensor on this core\n");
#endif
    } else if (craft_is_cmd(line, "vdd", &a)) {
        int mv = vdd_mv();
        char b[24];
        snprintf(b, sizeof b, "%d.%03d\n", mv / 1000, mv % 1000);
        craft_reply(b);
    } else if (craft_is_cmd(line, "pin", &a)) {
        return pin(a);
    } else if (craft_is_cmd(line, "watch", &a)) {
        watch_ms = a ? (uint32_t)atoi(a) : 1000;
        if (watch_ms && watch_ms < 50) watch_ms = 50;
        watch_link = craft_link();
        watch_at = craft_ms();
        craft_reply_int((int)watch_ms);
#if CRAFT_LOG
    } else if (craft_is_cmd(line, "note", &a)) {
        char *end = NULL;
        if (!craft_trusted()) { craft_reply("error: only over USB or a cable\n"); return true; }
        note_at = a ? (uint32_t)strtoul(a, &end, 10) : 0;
        note_left = a && *end ? (uint32_t)strtoul(end, NULL, 10) : 1;
        craft_reply_int((int)note_left);
#endif
    } else {
        return false;
    }
    return true;
}

static void line(const char *data, size_t len) {
    craft_reply("hello, ");
    craft_out(data, len);
    craft_reply("\n");
}

int main(void) {
    static const craft_device_t device = {
        .name = "hello", .title = "Hello", .what = "Hardcraft hello, an nRF52 to try",
        .command = command, .line = line,
        .help = "++blink [ms]  ++temp  ++vdd  ++pin P0.13 [0|1|in|up|down]  ++watch [ms]" NOTE_HELP "\n",
    };
#if CRAFT_LOG
    craft_log_names(events);
#endif
    craft_init(&device);
    for (;;) {
        craft_poll();
#if CRAFT_LOG
        note_poll();
#endif
        uint32_t now = craft_ms();
        if (blink_ms && now - blink_at >= blink_ms) {
            craft_led(!craft_led_state());
            blink_at = now;
        }
        if (watch_ms && now - watch_at >= watch_ms) {
#if HAS_TEMP
            reply_tenths("temp ", temp_tenths(), "", watch_link);
#else
            char b[24];
            int mv = vdd_mv();
            snprintf(b, sizeof b, "vdd %d.%03d\n", mv / 1000, mv % 1000);
            craft_send(watch_link, b);
#endif
            watch_at = now;
        }
    }
}
