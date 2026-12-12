// SPDX-License-Identifier: Apache-2.0
// CMSIS-DAP commands for SWD, with the SWD lines driven from the processor's GPIO.
//
// The pins are those of Raspberry Pi's own probe wiring, so a Pico wired for that works as it is:
//   GP2 SWCLK, GP3 SWDIO, GP1 nRESET (open drain), and ground. The LED shows a connected debugger.
// The target's supply: GP26 (ADC0) through a divider of 20 kΩ to the target's supply and 10 kΩ to ground, so a
// wrong wire up to about 10 V does no harm. Without the divider the reading means nothing.
// SWCLK and SWDIO can be swapped with a vendor command (0x80): the host tries both when nothing answers.
//
// SWD, as the target sees it: the host changes SWDIO while SWCLK is low and the target samples it on the rising
// edge; the target changes SWDIO after a rising edge and the host samples it before the next one. A transaction is
// an 8-bit request, a turnaround, a 3-bit acknowledge, then 32 data bits and a parity bit (with a turnaround
// before them when the target sends, or after the acknowledge when the host does).
#include <string.h>
#include "pico/stdlib.h"
#include "pico/unique_id.h"
#include "hardware/clocks.h"
#include "hardware/structs/sio.h"
#include "pico/bootrom.h"
#include "hardware/adc.h"
#include "dap.h"

// SWCLK and SWDIO may be swapped by a vendor command, for wires put on either way round
static uint32_t PIN_SWCLK = 2, PIN_SWDIO = 3;
#define PIN_RESET  1
#ifdef PICO_DEFAULT_LED_PIN
#define PIN_LED    PICO_DEFAULT_LED_PIN
#endif

// Commands
enum {
    ID_INFO = 0x00, ID_HOST_STATUS = 0x01, ID_CONNECT = 0x02, ID_DISCONNECT = 0x03, ID_TRANSFER_CONFIGURE = 0x04,
    ID_TRANSFER = 0x05, ID_TRANSFER_BLOCK = 0x06, ID_TRANSFER_ABORT = 0x07, ID_WRITE_ABORT = 0x08, ID_DELAY = 0x09,
    ID_RESET_TARGET = 0x0A, ID_SWJ_PINS = 0x10, ID_SWJ_CLOCK = 0x11, ID_SWJ_SEQUENCE = 0x12, ID_SWD_CONFIGURE = 0x13,
    ID_SWD_SEQUENCE = 0x1D, ID_INVALID = 0xFF,
    // Vendor commands of this probe
    ID_VENDOR_PINS = 0x80,      // [0x80, swap]: 0 SWCLK on GP2 and SWDIO on GP3, 1 the other way round
    ID_VENDOR_BOOTSEL = 0x81,   // restart into the chip's USB bootloader, for a new firmware
    ID_VENDOR_VREF = 0x82,      // the target's supply in millivolts (u16), from GP26 through a 3:1 divider
};
// Transfer request bits and acknowledges
#define REQ_APnDP     0x01
#define REQ_RnW       0x02
#define REQ_A32       0x0C
#define REQ_MATCH     0x10
#define REQ_MASK      0x20
#define ACK_OK        1
#define ACK_WAIT      2
#define ACK_FAULT     4
#define ACK_ERROR     8   // no acknowledge, or a parity error
#define ACK_MISMATCH  16
#define DP_RDBUFF     0x0C
#define DP_ABORT      0x00

static struct {
    uint32_t half;          // cycles of half a clock period
    uint8_t idle;           // idle cycles after each transfer
    uint16_t wait_retry, match_retry;
    uint32_t match_mask;
    uint8_t turnaround;     // clocks
    bool data_phase;        // clock the data phase after WAIT and FAULT too (overrun detection on)
    bool connected;
} dap = { .half = 10, .idle = 0, .wait_retry = 100, .match_retry = 0, .match_mask = 0xFFFFFFFF, .turnaround = 1 };

static char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];

const char *dap_serial(void) {
    if (!serial[0]) pico_get_unique_board_id_string(serial, sizeof serial);
    return serial;
}

// ---------------------------------------------------------------- the lines

static inline void delay(void) { busy_wait_at_least_cycles(dap.half); }
static inline void clk_lo(void) { sio_hw->gpio_clr = 1u << PIN_SWCLK; }
static inline void clk_hi(void) { sio_hw->gpio_set = 1u << PIN_SWCLK; }
static inline void dio_out(void) { sio_hw->gpio_oe_set = 1u << PIN_SWDIO; }
static inline void dio_in(void) { sio_hw->gpio_oe_clr = 1u << PIN_SWDIO; }
static inline void dio_set(uint32_t bit) {
    if (bit & 1) sio_hw->gpio_set = 1u << PIN_SWDIO; else sio_hw->gpio_clr = 1u << PIN_SWDIO;
}
static inline uint32_t dio_get(void) { return (sio_hw->gpio_in >> PIN_SWDIO) & 1; }

static inline void write_bit(uint32_t bit) { dio_set(bit); clk_lo(); delay(); clk_hi(); delay(); }
static inline uint32_t read_bit(void) { clk_lo(); delay(); uint32_t b = dio_get(); clk_hi(); delay(); return b; }
static inline void cycle(void) { clk_lo(); delay(); clk_hi(); delay(); }

static void write_bits(uint32_t n, const uint8_t *data) {
    for (uint32_t i = 0; i < n; i++) write_bit(data[i / 8] >> (i % 8));
}

static void pins_connect(void) {
    gpio_init(PIN_SWCLK); gpio_init(PIN_SWDIO);
    gpio_set_dir(PIN_SWCLK, GPIO_OUT); gpio_put(PIN_SWCLK, 1);
    gpio_pull_up(PIN_SWDIO); gpio_put(PIN_SWDIO, 1); gpio_set_dir(PIN_SWDIO, GPIO_OUT);
    gpio_set_slew_rate(PIN_SWCLK, GPIO_SLEW_RATE_FAST); gpio_set_slew_rate(PIN_SWDIO, GPIO_SLEW_RATE_FAST);
}

static void pins_release(void) {
    gpio_set_dir(PIN_SWCLK, GPIO_IN); gpio_set_dir(PIN_SWDIO, GPIO_IN);
}

static void reset_line(bool high) {
    if (high) gpio_set_dir(PIN_RESET, GPIO_IN);        // released: the target's own pull-up
    else { gpio_put(PIN_RESET, 0); gpio_set_dir(PIN_RESET, GPIO_OUT); }
}

static void led(bool on) {
#ifdef PIN_LED
    gpio_put(PIN_LED, on);
#endif
}

#define PIN_VREF   26
#define VREF_DIV   3

static uint32_t vref_mv(void) {
    adc_select_input(PIN_VREF - 26);
    uint32_t sum = 0;
    for (int i = 0; i < 16; i++) sum += adc_read();
    return sum * 3300 * VREF_DIV / (16 * 4095);
}

void dap_init(void) {
    adc_init();
    adc_gpio_init(PIN_VREF);
    gpio_init(PIN_RESET); gpio_pull_up(PIN_RESET); reset_line(true);
#ifdef PIN_LED
    gpio_init(PIN_LED); gpio_set_dir(PIN_LED, GPIO_OUT);
#endif
    pins_release();
}

static void set_clock(uint32_t hz) {
    if (!hz) hz = 1000000;
    // Each half period also costs some cycles for the GPIO writes and the loop: about 8 at this optimisation
    uint32_t half = clock_get_hz(clk_sys) / (2 * hz);
    dap.half = half > 8 ? half - 8 : 0;
}

// ---------------------------------------------------------------- one SWD transaction

static uint8_t swd_transfer(uint8_t req, uint32_t *data) {
    uint32_t a = req & 0x0F;
    uint32_t parity = __builtin_popcount(a) & 1;
    uint8_t head = 0x81 | (a << 1) | (parity << 5);
    for (int i = 0; i < 8; i++) write_bit(head >> i);
    dio_in();
    for (int i = 0; i < dap.turnaround; i++) cycle();
    uint32_t ack = read_bit() | read_bit() << 1 | read_bit() << 2;

    if (ack == ACK_OK) {
        if (req & REQ_RnW) {
            uint32_t v = 0, p = 0;
            for (int i = 0; i < 32; i++) { uint32_t b = read_bit(); v |= b << i; p ^= b; }
            uint32_t pb = read_bit();
            for (int i = 0; i < dap.turnaround; i++) cycle();
            dio_out();
            if (pb != p) ack = ACK_ERROR;
            else if (data) *data = v;
        } else {
            for (int i = 0; i < dap.turnaround; i++) cycle();
            dio_out();
            uint32_t v = *data, p = __builtin_popcount(v) & 1;
            for (int i = 0; i < 32; i++) write_bit(v >> i);
            write_bit(p);
        }
        dio_set(0);
        for (int i = 0; i < dap.idle; i++) write_bit(0);
        dio_set(1);
        return ack;
    }
    if (ack == ACK_WAIT || ack == ACK_FAULT) {
        if (dap.data_phase && (req & REQ_RnW)) for (int i = 0; i < 33; i++) cycle();
        for (int i = 0; i < dap.turnaround; i++) cycle();
        dio_out();
        if (dap.data_phase && !(req & REQ_RnW)) for (int i = 0; i < 33; i++) write_bit(0);
        dio_set(1);
        return ack;
    }
    // No acknowledge or a garbled one: wait out a data phase the target may still clock out
    for (int i = 0; i < dap.turnaround + 33; i++) cycle();
    dio_out();
    dio_set(1);
    return ACK_ERROR | ack;
}

static uint8_t transfer_retry(uint8_t req, uint32_t *data) {
    uint8_t ack;
    uint32_t n = 0;
    do ack = swd_transfer(req, data);
    while (ack == ACK_WAIT && n++ < dap.wait_retry);
    return ack;
}

// ---------------------------------------------------------------- the commands

static inline uint16_t get16(const uint8_t *p) { return p[0] | p[1] << 8; }
static inline uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static inline uint8_t *put32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; return p + 4; }

static uint32_t info(uint8_t id, uint8_t *out) {
    const char *s = NULL;
    switch (id) {
    case 0x01: s = "Hardcraft"; break;
    case 0x02: s = "Hardcraft CMSIS-DAP"; break;
    case 0x03: s = dap_serial(); break;
    case 0x04: s = "2.1.0"; break;
    case 0x09: s = PROBE_VERSION; break;
    case 0xF0: out[0] = 1; out[1] = 0x01; return 2;                       // SWD
    case 0xFB: out[0] = 1; out[1] = DAP_PACKET_COUNT; return 2;
    case 0xFF: out[0] = 2; out[1] = DAP_PACKET_SIZE; out[2] = 0; return 3;
    default: out[0] = 0; return 1;
    }
    size_t n = strlen(s) + 1;
    out[0] = n;
    memcpy(out + 1, s, n);
    return 1 + n;
}

// DAP_Transfer: AP reads are posted (the value comes with the next AP access or RDBUFF), so the reply carries each
// read's own value: an AP read is sent, and its value is collected by the next AP read or by a read of RDBUFF.
static uint32_t transfer(const uint8_t *req, uint8_t *res) {
    uint32_t count = req[2], done = 0;                            // req[1] is the DAP index (one target)
    const uint8_t *p = req + 3;
    uint8_t *out = res + 3, ack = ACK_OK;
    bool post_read = false, check_write = false;
    uint32_t data;

    for (; done < count; done++) {
        uint8_t r = *p++;
        if (r & REQ_RnW) {
            if (r & REQ_MATCH) {
                uint32_t match = get32(p); p += 4;
                if (post_read) {                                   // collect the pending read first
                    ack = transfer_retry(DP_RDBUFF | REQ_RnW, &data);
                    if (ack != ACK_OK) break;
                    out = put32(out, data);
                    post_read = false;
                }
                uint32_t n = dap.match_retry;
                for (;;) {
                    if (r & REQ_APnDP) {
                        ack = transfer_retry(r, NULL);
                        if (ack != ACK_OK) break;
                        ack = transfer_retry(DP_RDBUFF | REQ_RnW, &data);
                    } else ack = transfer_retry(r, &data);
                    if (ack != ACK_OK || (data & dap.match_mask) == match || !n--) break;
                }
                if (ack == ACK_OK && (data & dap.match_mask) != match) ack |= ACK_MISMATCH;
                if (ack != ACK_OK) break;
            } else if (r & REQ_APnDP) {
                ack = transfer_retry(r, &data);
                if (ack != ACK_OK) break;
                if (post_read) out = put32(out, data);
                post_read = true;
            } else {
                if (post_read) {
                    ack = transfer_retry(DP_RDBUFF | REQ_RnW, &data);
                    if (ack != ACK_OK) break;
                    out = put32(out, data);
                    post_read = false;
                }
                ack = transfer_retry(r, &data);
                if (ack != ACK_OK) break;
                out = put32(out, data);
            }
            check_write = false;
        } else {
            if (post_read) {
                ack = transfer_retry(DP_RDBUFF | REQ_RnW, &data);
                if (ack != ACK_OK) break;
                out = put32(out, data);
                post_read = false;
            }
            data = get32(p); p += 4;
            if (r & REQ_MASK) { dap.match_mask = data; ack = ACK_OK; }
            else {
                ack = transfer_retry(r, &data);
                if (ack != ACK_OK) break;
                check_write = true;
            }
        }
    }
    if (ack == ACK_OK && (post_read || check_write)) {
        // The last read's value, or a read that shows the last write went through
        ack = transfer_retry(DP_RDBUFF | REQ_RnW, &data);
        if (post_read && ack == ACK_OK) out = put32(out, data);
    }
    res[1] = done;
    res[2] = ack;
    return out - res;
}

static uint32_t transfer_block(const uint8_t *req, uint8_t *res) {
    uint32_t count = get16(req + 2), done = 0;
    uint8_t r = req[4], ack = ACK_OK;
    const uint8_t *p = req + 5;
    uint8_t *out = res + 4;
    uint32_t data;

    if (r & REQ_RnW) {
        if (r & REQ_APnDP) {
            ack = transfer_retry(r, NULL);                        // the first read only starts
            for (; ack == ACK_OK && done < count; done++) {
                ack = transfer_retry(done + 1 == count ? (DP_RDBUFF | REQ_RnW) : r, &data);
                if (ack != ACK_OK) break;
                out = put32(out, data);
            }
        } else {
            for (; done < count; done++) {
                ack = transfer_retry(r, &data);
                if (ack != ACK_OK) break;
                out = put32(out, data);
            }
        }
    } else {
        for (; done < count; done++) {
            data = get32(p); p += 4;
            ack = transfer_retry(r, &data);
            if (ack != ACK_OK) break;
        }
        if (ack == ACK_OK) ack = transfer_retry(DP_RDBUFF | REQ_RnW, NULL);
    }
    res[1] = done; res[2] = done >> 8; res[3] = ack;
    return out - res;
}

static uint32_t swd_sequence(const uint8_t *req, uint8_t *res) {
    uint32_t n = req[1];
    const uint8_t *p = req + 2;
    uint8_t *out = res + 2;
    for (uint32_t s = 0; s < n; s++) {
        uint8_t info = *p++;
        uint32_t bits = info & 0x3F ? info & 0x3F : 64;
        if (info & 0x80) {
            dio_in();
            for (uint32_t i = 0; i < bits; i += 8) {
                uint8_t b = 0;
                for (uint32_t k = 0; k < 8 && i + k < bits; k++) b |= read_bit() << k;
                *out++ = b;
            }
            dio_out();
        } else {
            write_bits(bits, p);
            p += (bits + 7) / 8;
        }
    }
    res[1] = 0;
    return out - res;
}

uint32_t dap_command(const uint8_t *req, uint8_t *res) {
    res[0] = req[0];
    switch (req[0]) {
    case ID_INFO: return 1 + info(req[1], res + 1);
    case ID_HOST_STATUS:
        if (req[1] == 0) led(req[2]);
        res[1] = 0; return 2;
    case ID_CONNECT:
        if (req[1] == 0 || req[1] == 1) { pins_connect(); dap.connected = true; res[1] = 1; }
        else res[1] = 0;
        return 2;
    case ID_DISCONNECT: pins_release(); dap.connected = false; led(false); res[1] = 0; return 2;
    case ID_TRANSFER_CONFIGURE:
        dap.idle = req[1]; dap.wait_retry = get16(req + 2); dap.match_retry = get16(req + 4);
        res[1] = 0; return 2;
    case ID_TRANSFER: return transfer(req, res);
    case ID_TRANSFER_BLOCK: return transfer_block(req, res);
    case ID_TRANSFER_ABORT: return 0;               // transfers here run to their end before the next command
    case ID_WRITE_ABORT: {
        uint32_t v = get32(req + 2);
        res[1] = transfer_retry(DP_ABORT, &v) == ACK_OK ? 0 : 0xFF;
        return 2;
    }
    case ID_DELAY: busy_wait_us(get16(req + 1)); res[1] = 0; return 2;
    case ID_RESET_TARGET: res[1] = 0; res[2] = 0; return 3;   // no chip-specific reset: the host uses nRESET or AIRCR
    case ID_SWJ_PINS: {
        uint8_t value = req[1], select = req[2];
        uint32_t wait = get32(req + 3);
        if (select & 0x01) gpio_put(PIN_SWCLK, value & 0x01);
        if (select & 0x02) gpio_put(PIN_SWDIO, (value >> 1) & 1);
        if (select & 0x80) reset_line(value & 0x80);
        if (wait) {
            absolute_time_t end = make_timeout_time_us(wait);
            while (!time_reached(end)) {
                if ((select & 0x80) && (((value & 0x80) != 0) == gpio_get(PIN_RESET))) break;
            }
        }
        res[1] = gpio_get(PIN_SWCLK) | gpio_get(PIN_SWDIO) << 1 | gpio_get(PIN_RESET) << 7;
        return 2;
    }
    case ID_SWJ_CLOCK: set_clock(get32(req + 1)); res[1] = 0; return 2;
    case ID_SWJ_SEQUENCE: {
        uint32_t bits = req[1] ? req[1] : 256;
        write_bits(bits, req + 2);
        res[1] = 0; return 2;
    }
    case ID_SWD_CONFIGURE:
        dap.turnaround = (req[1] & 3) + 1; dap.data_phase = (req[1] >> 2) & 1;
        res[1] = 0; return 2;
    case ID_SWD_SEQUENCE: return swd_sequence(req, res);
    case ID_VENDOR_PINS: {
        bool on = dap.connected;
        pins_release();
        PIN_SWCLK = req[1] ? 3 : 2; PIN_SWDIO = req[1] ? 2 : 3;
        gpio_disable_pulls(2); gpio_disable_pulls(3);
        if (on) pins_connect();
        res[1] = 0; return 2;
    }
    case ID_VENDOR_VREF: {
        uint32_t mv = vref_mv();
        res[1] = mv; res[2] = mv >> 8;
        return 3;
    }
    case ID_VENDOR_BOOTSEL: rom_reset_usb_boot(0, 0); return 0;
    default: res[0] = ID_INVALID; return 1;
    }
}
