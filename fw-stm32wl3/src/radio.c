// SPDX-License-Identifier: Apache-2.0
// ++radio for the STM32WL3's sub-GHz radio (MR_SUBG): 2-GFSK packets of the radio's basic format, sent and received,
// and the signal level on the channel. Written from the reference manual (RM0511) by its registers; no HAL.
//
// A packet on the air: a preamble of 16 bit pairs 0101, a 32-bit sync word (0x88888888), a length byte, up to 255
// bytes whitened, and a 16-bit CRC (polynomial 0x1021). Two WL3 boards with the same settings hear each other.
//
// The radio needs the 48 MHz crystal (HSE), with the core's 64 MHz PLL locked on it, and the SMPS set for the
// board's inductor; all are started at the first ++radio. Received packets come out as lines to the link that asked
// for listening, from craft_poll().
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "hal.h"
#include "stm32wl3.h"

#define XO_HZ  48000000u                    // the crystal
#define DIG_HZ (XO_HZ / 3)                  // the radio's digital clock
#define MAX_FRAME 255

// The bandwidths of the channel filter for exponent 0; each exponent halves them (RM0511, the channel filter table)
static const uint32_t chflt0[16] = { 1600000, 1510000, 1422000, 1332000, 1244000, 1154000, 1066000, 976000,
                                     888000, 800000, 755600, 711100, 666700, 622200, 577800, 533300 };

static struct {
    uint32_t hz, rate, dev, bw;
    int dbm;
} cfg = { 868300000, 38400, 20000, 100000, 10 };

static enum { OFF, IDLE, LISTENING } state;
static craft_link_t rx_link;
static uint8_t txbuf[MAX_FRAME], rxbuf[MAX_FRAME];
static uint32_t received, bad_crc;

#define FIELD(reg, name, v) ((reg) = ((reg) & ~name##_Msk) | (((uint32_t)(v) << name##_Pos) & name##_Msk))

// ---- the clocks and the supply

static bool clocks(void) {
    // The crystal's drive as ST's board files set it, then the crystal itself
    FIELD(RCC->RFSWHSECR, RCC_RFSWHSECR_SWXOTUNE, 32);
    FIELD(RCC->RFSWHSECR, RCC_RFSWHSECR_ISTARTUP, 0);
    FIELD(RCC->RFSWHSECR, RCC_RFSWHSECR_AMPLTHRESH, 0);
    FIELD(RCC->RFSWHSECR, RCC_RFSWHSECR_GMC, 40);
    RCC->CR |= RCC_CR_HSEON;
    uint32_t t = craft_ms();
    while (!(RCC->CR & RCC_CR_HSERDY)) if (craft_ms() - t > 100) return false;
    // The 64 MHz oscillator locked on it, and the crystal's buffer for the radio's PLL
    RCC->CR |= RCC_CR_HSIPLLON | RCC_CR_HSEPLLBUFON;
    t = craft_ms();
    while (!(RCC->CR & RCC_CR_HSIPLLRDY)) if (craft_ms() - t > 100) return false;
    // The SMPS feeds the power amplifier: set for a 10 uH inductor with 4.7 uF, as on the Nucleo
    FIELD(PWR->CR5, PWR_CR5_SMPSBOMSEL, 2);
    RCC->APB2RSTR |= RCC_APB2RSTR_MRSUBGRST;
    RCC->APB2RSTR &= ~RCC_APB2RSTR_MRSUBGRST;
    RCC->APB2ENR |= RCC_APB2ENR_MRSUBGEN;
    (void)RCC->APB2ENR;
    return true;
}

// ---- the settings

static void set_freq(uint32_t hz) {
    uint32_t b = hz >= 826000000u ? 4 : hz >= 413000000u ? 8 : 12;                 // the synthesizer's band divider
    const uint64_t word = ((uint64_t)hz * b << 20) / XO_HZ;
    FIELD(MR_SUBG_GLOB_DYNAMIC->SYNTH_FREQ, MR_SUBG_GLOB_DYNAMIC_SYNTH_FREQ_SYNTH_INT, word >> 20);
    FIELD(MR_SUBG_GLOB_DYNAMIC->SYNTH_FREQ, MR_SUBG_GLOB_DYNAMIC_SYNTH_FREQ_SYNTH_FRAC, word & 0xfffff);
    FIELD(MR_SUBG_GLOB_DYNAMIC->ADDITIONAL_CTRL, MR_SUBG_GLOB_DYNAMIC_ADDITIONAL_CTRL_CH_NUM, 0);
    volatile uint32_t *const pll_in = (volatile uint32_t *)((uint32_t)MR_SUBG_RADIO + 0x10c);   // not named in the header
    if (b == 12) *pll_in |= 1u << 6;                        // the divider by 12 for the lowest band
    else *pll_in &= ~(1u << 6);
    FIELD(MR_SUBG_GLOB_DYNAMIC->SYNTH_FREQ, MR_SUBG_GLOB_DYNAMIC_SYNTH_FREQ_BS, b == 4 ? 0 : 1);
    MR_SUBG_GLOB_DYNAMIC->VCO_CAL_CONFIG |= MR_SUBG_GLOB_DYNAMIC_VCO_CAL_CONFIG_VCO_CALIB_REQ;  // calibrate at next use
}

// Data rate: DIG_HZ * (65536 + M) * 2^E / 2^33 (E 1..14), DIG_HZ * M / 2^32 (E 0)
static uint32_t rate_of(uint32_t m, uint32_t e) {
    return e ? (uint32_t)(((uint64_t)DIG_HZ * (65536 + m)) >> (33 - e)) : (uint32_t)(((uint64_t)DIG_HZ * m) >> 32);
}
static void set_rate(uint32_t bps) {
    uint32_t e = 0;
    while (e < 14 && rate_of(0xffff, e) < bps) e++;
    int64_t m = e ? (int64_t)((((uint64_t)bps << (33 - e)) + DIG_HZ / 2) / DIG_HZ) - 65536
                  : (int64_t)((((uint64_t)bps << 32) + DIG_HZ / 2) / DIG_HZ);
    if (m < 0) m = 0;
    if (m > 0xffff) m = 0xffff;
    FIELD(MR_SUBG_GLOB_DYNAMIC->MOD0_CONFIG, MR_SUBG_GLOB_DYNAMIC_MOD0_CONFIG_DATARATE_M, m);
    FIELD(MR_SUBG_GLOB_DYNAMIC->MOD0_CONFIG, MR_SUBG_GLOB_DYNAMIC_MOD0_CONFIG_DATARATE_E, e);
}

// Deviation: XO_HZ * (256 + M) * 2^(E-1) / 2^22 (E 1..11), XO_HZ * M / 2^22 (E 0)
static uint32_t dev_of(uint32_t m, uint32_t e) {
    return (uint32_t)(((uint64_t)XO_HZ * (e ? (256 + m) << (e - 1) : m)) >> 22);
}
static void set_dev(uint32_t hz) {
    uint32_t e = 0;
    while (e < 11 && dev_of(255, e) < hz) e++;
    int64_t m = e ? (int64_t)((((uint64_t)hz << (23 - e)) + XO_HZ / 2) / XO_HZ) - 256
                  : (int64_t)((((uint64_t)hz << 22) + XO_HZ / 2) / XO_HZ);
    if (m < 0) m = 0;
    if (m > 255) m = 255;
    FIELD(MR_SUBG_GLOB_DYNAMIC->MOD1_CONFIG, MR_SUBG_GLOB_DYNAMIC_MOD1_CONFIG_FDEV_M, m);
    FIELD(MR_SUBG_GLOB_DYNAMIC->MOD1_CONFIG, MR_SUBG_GLOB_DYNAMIC_MOD1_CONFIG_FDEV_E, e);
}

// The channel filter nearest the bandwidth asked for; the intermediate frequency follows it
static uint32_t set_bw(uint32_t hz) {
    uint32_t best = 0, bm = 0, be = 0;
    for (uint32_t e = 0; e < 10; e++)
        for (uint32_t m = 0; m < 16; m++) {
            const uint32_t b = chflt0[m] >> e;
            if (!best || (b > hz ? b - hz : hz - b) < (best > hz ? best - hz : hz - best)) { best = b; bm = m; be = e; }
        }
    FIELD(MR_SUBG_GLOB_DYNAMIC->MOD1_CONFIG, MR_SUBG_GLOB_DYNAMIC_MOD1_CONFIG_CHFLT_M, bm);
    FIELD(MR_SUBG_GLOB_DYNAMIC->MOD1_CONFIG, MR_SUBG_GLOB_DYNAMIC_MOD1_CONFIG_CHFLT_E, be);
    const uint32_t if_khz = best > 400000 ? 600 : 300;
    if (best > 400000) MR_SUBG_GLOB_STATIC->IF_CTRL |= MR_SUBG_GLOB_STATIC_IF_CTRL_IF_MODE;
    else MR_SUBG_GLOB_STATIC->IF_CTRL &= ~MR_SUBG_GLOB_STATIC_IF_CTRL_IF_MODE;
    const uint32_t offset = (uint32_t)((uint64_t)if_khz * 1000 * 65536 / DIG_HZ);
    FIELD(MR_SUBG_GLOB_STATIC->IF_CTRL, MR_SUBG_GLOB_STATIC_IF_CTRL_IF_OFFSET_ANA, offset);
    FIELD(MR_SUBG_GLOB_STATIC->IF_CTRL, MR_SUBG_GLOB_STATIC_IF_CTRL_IF_OFFSET_DIG, offset);
    return best;
}

// The power amplifier through the board's TX_HP pin, up to 16 dBm; levels in half-dB steps below its top (0x51),
// ramped up over the eight steps
static void set_power(int dbm) {
    if (dbm > 16) dbm = 16;
    if (dbm < -20) dbm = -20;
    MR_SUBG_GLOB_STATIC->PA_CONFIG |= MR_SUBG_GLOB_STATIC_PA_CONFIG_PA_RAMP_ENABLE;
    FIELD(MR_SUBG_GLOB_STATIC->PA_CONFIG, MR_SUBG_GLOB_STATIC_PA_CONFIG_PA_MODE, 0);
    FIELD(MR_SUBG_GLOB_STATIC->PA_CONFIG, MR_SUBG_GLOB_STATIC_PA_CONFIG_PA_DRV_MODE, 2);
    FIELD(MR_SUBG_GLOB_STATIC->PA_CONFIG, MR_SUBG_GLOB_STATIC_PA_CONFIG_PA_LEVEL_MAX_INDEX, 7);
    MR_SUBG_RADIO->PA_REG &= ~MR_SUBG_RADIO_PA_REG_PA_DEGEN_ON;
    int level = 0x51 - (16 - dbm) * 2;
    uint32_t lo = 0, hi = 0;
    for (int i = 7; i >= 0; i--) {
        if (level < 0) level = 0;
        if (i < 4) lo |= (uint32_t)level << (i * 8); else hi |= (uint32_t)level << ((i & 3) * 8);
        level -= 10;
    }
    MR_SUBG_GLOB_STATIC->PA_LEVEL_3_0 = lo;
    MR_SUBG_GLOB_STATIC->PA_LEVEL_7_4 = hi;
}

static void apply(void) {
    set_freq(cfg.hz);
    set_rate(cfg.rate);
    set_dev(cfg.dev);
    cfg.bw = set_bw(cfg.bw);
    set_power(cfg.dbm);
}

static bool start(void) {
    if (state != OFF) return true;
    if (!clocks()) return false;
    // Design values of the demodulator (from ST's own start-up of the radio)
    FIELD(MR_SUBG_RADIO->AFC1_CONFIG, MR_SUBG_RADIO_AFC1_CONFIG_AFC_FAST_PERIOD, 0x18);
    FIELD(MR_SUBG_RADIO->CLKREC_CTRL0, MR_SUBG_RADIO_CLKREC_CTRL0_PSTFLT_LEN, 1);
    FIELD(MR_SUBG_RADIO->CLKREC_CTRL0, MR_SUBG_RADIO_CLKREC_CTRL0_CLKREC_P_GAIN_FAST, 3);
    FIELD(MR_SUBG_RADIO->CLKREC_CTRL0, MR_SUBG_RADIO_CLKREC_CTRL0_CLKREC_I_GAIN_FAST, 8);
    FIELD(MR_SUBG_RADIO->CLKREC_CTRL1, MR_SUBG_RADIO_CLKREC_CTRL1_CLKREC_ALGO_SEL, 0);
    FIELD(MR_SUBG_RADIO->CLKREC_CTRL1, MR_SUBG_RADIO_CLKREC_CTRL1_CLKREC_P_GAIN_SLOW, 5);
    FIELD(MR_SUBG_RADIO->CLKREC_CTRL1, MR_SUBG_RADIO_CLKREC_CTRL1_CLKREC_I_GAIN_SLOW, 12);
    FIELD(MR_SUBG_GLOB_STATIC->DSSS_CTRL, MR_SUBG_GLOB_STATIC_DSSS_CTRL_ACQ_HITS, 3);
    FIELD(MR_SUBG_GLOB_STATIC->DSSS_CTRL, MR_SUBG_GLOB_STATIC_DSSS_CTRL_ACQ_WINDOW, 4);
    MR_SUBG_RADIO->RF_FSM7_TIMEOUT = 0x0f;                          // keeps the gain control from glitching
    // 2-GFSK, BT 0.5, no spreading
    FIELD(MR_SUBG_GLOB_STATIC->AS_QI_CTRL, MR_SUBG_GLOB_STATIC_AS_QI_CTRL_AS_EQU_CTRL, 2);
    FIELD(MR_SUBG_GLOB_DYNAMIC->MOD0_CONFIG, MR_SUBG_GLOB_DYNAMIC_MOD0_CONFIG_BT_SEL, 1);
    FIELD(MR_SUBG_GLOB_DYNAMIC->MOD0_CONFIG, MR_SUBG_GLOB_DYNAMIC_MOD0_CONFIG_MOD_TYPE, 2);
    FIELD(MR_SUBG_GLOB_STATIC->DSSS_CTRL, MR_SUBG_GLOB_STATIC_DSSS_CTRL_DSSS_EN, 0);
    FIELD(MR_SUBG_GLOB_STATIC->DSSS_CTRL, MR_SUBG_GLOB_STATIC_DSSS_CTRL_SPREADING_EXP, 0);
    FIELD(MR_SUBG_GLOB_STATIC->DSSS_CTRL, MR_SUBG_GLOB_STATIC_DSSS_CTRL_ACQ_THR, 0);
    // The basic packet
    uint32_t pc = MR_SUBG_GLOB_STATIC->PCKT_CTRL;
    pc &= ~(MR_SUBG_GLOB_STATIC_PCKT_CTRL_PCKT_FORMAT_Msk | MR_SUBG_GLOB_STATIC_PCKT_CTRL_CODING_SEL_Msk
            | MR_SUBG_GLOB_STATIC_PCKT_CTRL_TX_MODE_Msk | MR_SUBG_GLOB_STATIC_PCKT_CTRL_RX_MODE_Msk);
    FIELD(pc, MR_SUBG_GLOB_STATIC_PCKT_CTRL_WHIT_INIT, 0x1ff);
    pc |= MR_SUBG_GLOB_STATIC_PCKT_CTRL_WHIT_EN;
    MR_SUBG_GLOB_STATIC->PCKT_CTRL = pc;
    MR_SUBG_GLOB_STATIC->PCKT_CONFIG = 16u << MR_SUBG_GLOB_STATIC_PCKT_CONFIG_PREAMBLE_LENGTH_Pos     // 0101, no postamble
        | MR_SUBG_GLOB_STATIC_PCKT_CONFIG_FIX_VAR_LEN | MR_SUBG_GLOB_STATIC_PCKT_CONFIG_SYNC_PRESENT  // a length byte
        | 31u << MR_SUBG_GLOB_STATIC_PCKT_CONFIG_SYNC_LEN_Pos | 3u << MR_SUBG_GLOB_STATIC_PCKT_CONFIG_CRC_MODE_Pos;
    MR_SUBG_GLOB_STATIC->SYNC = 0x88888888;
    MR_SUBG_GLOB_STATIC->CRC_INIT = 0xffffffff;
    MR_SUBG_GLOB_STATUS->RFSEQ_IRQ_STATUS = 0xffffffff;
    apply();
    state = IDLE;
    return true;
}

// TX and RX go through ST's sequence: a write of the synthesizer's engineering register around the command
static void strobe(uint32_t cmd) {
    volatile uint32_t *const synth_eng = (volatile uint32_t *)((uint32_t)MR_SUBG_RADIO + 0xc0);
    const uint32_t was = MR_SUBG_GLOB_DYNAMIC->COMMAND;
    if (cmd == 1 || cmd == 2) {
        MR_SUBG_GLOB_DYNAMIC->COMMAND = (was & MR_SUBG_GLOB_DYNAMIC_COMMAND_BACK2LOCKON) | MR_SUBG_GLOB_DYNAMIC_COMMAND_BACK2ACTIVE;
        *synth_eng = 0x87;
        MR_SUBG_GLOB_DYNAMIC->COMMAND = (was & ~MR_SUBG_GLOB_DYNAMIC_COMMAND_COMMAND_ID_Msk) | cmd;
        for (volatile int i = 0; i < 3; i++) {}
        *synth_eng = 0x07;
    } else {
        MR_SUBG_GLOB_DYNAMIC->COMMAND = (was & ~MR_SUBG_GLOB_DYNAMIC_COMMAND_COMMAND_ID_Msk) | cmd;
    }
}

static bool wait_flag(uint32_t flags, uint32_t ms) {
    const uint32_t t = craft_ms();
    while (!(MR_SUBG_GLOB_STATUS->RFSEQ_IRQ_STATUS & flags)) if (craft_ms() - t > ms) return false;
    return true;
}

static void stop(void) {                                    // back to idle from listening
    MR_SUBG_GLOB_STATUS->RFSEQ_IRQ_STATUS = MR_SUBG_GLOB_STATUS_RFSEQ_IRQ_STATUS_SABORT_DONE_F;
    strobe(5);                                              // SABORT
    wait_flag(MR_SUBG_GLOB_STATUS_RFSEQ_IRQ_STATUS_SABORT_DONE_F, 20);
    MR_SUBG_GLOB_STATUS->RFSEQ_IRQ_STATUS = 0xffffffff;
}

static void listen(void) {
    MR_SUBG_GLOB_STATIC->DATABUFFER0_PTR = (uint32_t)rxbuf;
    FIELD(MR_SUBG_GLOB_STATIC->DATABUFFER_SIZE, MR_SUBG_GLOB_STATIC_DATABUFFER_SIZE_DATABUFFER_SIZE, MAX_FRAME);
    MR_SUBG_GLOB_DYNAMIC->RX_TIMER = 0;                     // no time limit
    MR_SUBG_GLOB_STATUS->RFSEQ_IRQ_STATUS = 0xffffffff;
    strobe(2);
}

static int rssi_dbm(uint32_t reg) { return (int)(reg / 2) - 160; }      // the RSSI registers count half dB

static const char *send(const uint8_t *data, int n) {
    const bool was = state == LISTENING;
    if (was) stop();
    memcpy(txbuf, data, (size_t)n);
    MR_SUBG_GLOB_STATIC->DATABUFFER0_PTR = (uint32_t)txbuf;
    FIELD(MR_SUBG_GLOB_STATIC->DATABUFFER_SIZE, MR_SUBG_GLOB_STATIC_DATABUFFER_SIZE_DATABUFFER_SIZE, n);
    FIELD(MR_SUBG_GLOB_DYNAMIC->PCKTLEN_CONFIG, MR_SUBG_GLOB_DYNAMIC_PCKTLEN_CONFIG_PCKTLEN, n);
    MR_SUBG_GLOB_STATUS->RFSEQ_IRQ_STATUS = 0xffffffff;
    strobe(1);
    const bool ok = wait_flag(MR_SUBG_GLOB_STATUS_RFSEQ_IRQ_STATUS_TX_DONE_F, 50 + (uint32_t)(n + 16) * 8000 / cfg.rate);
    const uint32_t irq = MR_SUBG_GLOB_STATUS->RFSEQ_IRQ_STATUS;
    MR_SUBG_GLOB_STATUS->RFSEQ_IRQ_STATUS = 0xffffffff;
    if (was) listen();
    if (!ok) {
        static char e[64];
        snprintf(e, sizeof e, "error: not sent (flags %08lx, state %lu)\n", (unsigned long)irq,
                 (unsigned long)(MR_SUBG_GLOB_STATUS->RADIO_FSM_INFO & 0x1f));
        return e;
    }
    return NULL;
}

// ---- received packets, from craft_poll()

void wl3_radio_poll(void) {
    if (state != LISTENING) return;
    const uint32_t irq = MR_SUBG_GLOB_STATUS->RFSEQ_IRQ_STATUS;
    const uint32_t done = MR_SUBG_GLOB_STATUS_RFSEQ_IRQ_STATUS_RX_OK_F | MR_SUBG_GLOB_STATUS_RFSEQ_IRQ_STATUS_RX_CRC_ERROR_F
                        | MR_SUBG_GLOB_STATUS_RFSEQ_IRQ_STATUS_RX_TIMEOUT_F;
    if (!(irq & done)) return;
    if (irq & (MR_SUBG_GLOB_STATUS_RFSEQ_IRQ_STATUS_RX_OK_F | MR_SUBG_GLOB_STATUS_RFSEQ_IRQ_STATUS_RX_CRC_ERROR_F)) {
        const bool crc_ok = irq & MR_SUBG_GLOB_STATUS_RFSEQ_IRQ_STATUS_RX_OK_F;
        int n = (int)(MR_SUBG_GLOB_STATUS->RX_INFO_REG & MR_SUBG_GLOB_STATUS_RX_INFO_REG_RX_PCKTLEN_OUT_Msk);
        if (n > MAX_FRAME) n = MAX_FRAME;
        const int dbm = rssi_dbm(MR_SUBG_GLOB_STATUS->RX_INDICATOR & MR_SUBG_GLOB_STATUS_RX_INDICATOR_RSSI_LEVEL_ON_SYNC_Msk);
        received++;
        if (!crc_ok) bad_crc++;
        static char line[40 + 2 * MAX_FRAME];
        int o = snprintf(line, sizeof line, "rx %ddBm%s len %d ", dbm, crc_ok ? "" : " bad-crc", n);
        for (int i = 0; i < n; i++) o += snprintf(line + o, sizeof line - (size_t)o, "%02x", rxbuf[i]);
        snprintf(line + o, sizeof line - (size_t)o, "\n");
        craft_send(rx_link, line);
    }
    listen();
}

// ---- ++radio

// "868.3" MHz in Hz, without the floating point of the C library
static uint32_t mhz_to_hz(const char *a) {
    uint32_t hz = 0, unit = 1000000;
    for (; *a >= '0' && *a <= '9'; a++) hz = hz * 10 + (uint32_t)(*a - '0');
    if (hz > 4000) return 0;
    hz *= 1000000;
    if (*a == '.')
        for (a++; *a >= '0' && *a <= '9' && unit > 1; a++) { unit /= 10; hz += (uint32_t)(*a - '0') * unit; }
    return hz;
}

static bool word(const char **a, const char *w) {
    const size_t n = strlen(w);
    if (strncmp(*a, w, n) || ((*a)[n] && (*a)[n] != ' ')) return false;
    *a += n;
    while (**a == ' ') (*a)++;
    return true;
}

static void status(void) {
    char b[160];
    snprintf(b, sizeof b, "radio %s, %lu.%03lu MHz, %lu bps 2-GFSK, deviation %lu Hz, filter %lu Hz, %d dBm; "
             "%lu received, %lu bad CRC\n", state == OFF ? "off" : state == IDLE ? "idle" : "listening",
             (unsigned long)(cfg.hz / 1000000), (unsigned long)(cfg.hz / 1000 % 1000), (unsigned long)cfg.rate,
             (unsigned long)cfg.dev, (unsigned long)cfg.bw, cfg.dbm, (unsigned long)received, (unsigned long)bad_crc);
    craft_reply(b);
}

static const char help[] =
    "++radio: the state | freq MHz (826-958, 413-479, 276-318) | rate BPS | dev HZ | bw HZ | power DBM (-20..16) | "
    "send HEX | listen | rssi | off\n";

void wl3_radio_command(const char *a) {
    if (!a) a = "";
    if (word(&a, "help")) { craft_reply(help); return; }
    if (word(&a, "off")) {
        if (state == LISTENING) stop();
        if (state != OFF) state = IDLE;
        rx_link = 0;
        status();
        return;
    }
    if (!start()) { craft_reply("error: the radio's crystal does not start\n"); return; }
    if (!*a) { status(); return; }
    const bool was = state == LISTENING;
    if (word(&a, "freq")) {
        const uint32_t hz = mhz_to_hz(a);
        if (!((hz >= 826000000u && hz <= 958000000u) || (hz >= 413000000u && hz <= 479000000u)
              || (hz >= 275500000u && hz <= 318500000u))) { craft_reply("error: 826-958, 413-479 or 276-318 MHz\n"); return; }
        cfg.hz = hz;
    } else if (word(&a, "rate")) {
        const long v = atol(a);
        if (v < 100 || v > 300000) { craft_reply("error: 100 to 300000 bps\n"); return; }
        cfg.rate = (uint32_t)v;
    } else if (word(&a, "dev")) {
        const long v = atol(a);
        if (v < 100 || v > 500000) { craft_reply("error: 100 to 500000 Hz\n"); return; }
        cfg.dev = (uint32_t)v;
    } else if (word(&a, "bw")) {
        const long v = atol(a);
        if (v < 1000 || v > 1600000) { craft_reply("error: 1000 to 1600000 Hz\n"); return; }
        cfg.bw = (uint32_t)v;
    } else if (word(&a, "power")) {
        const int v = atoi(a);
        if (v < -20 || v > 16) { craft_reply("error: -20 to 16 dBm\n"); return; }
        cfg.dbm = v;
    } else if (word(&a, "send")) {
        uint8_t f[MAX_FRAME];
        int n = 0;
        for (; a[0] && a[1] && n < MAX_FRAME; a += 2) {
            char h[3] = { a[0], a[1], 0 }, *end;
            f[n++] = (uint8_t)strtoul(h, &end, 16);
            if (*end) { craft_reply("error: send HEX, up to 255 bytes\n"); return; }
        }
        if (!n || *a) { craft_reply("error: send HEX, up to 255 bytes\n"); return; }
        const char *e = send(f, n);
        craft_reply(e ? e : "sent\n");
        return;
    } else if (word(&a, "listen")) {
        rx_link = craft_link();
        if (state != LISTENING) { state = LISTENING; listen(); }
        status();
        return;
    } else if (word(&a, "rssi")) {
        // The level now, in RX: listening, or briefly started for it
        if (state != LISTENING) listen();
        craft_wait_us(2000);
        const int dbm = rssi_dbm((MR_SUBG_GLOB_STATUS->RX_INDICATOR & MR_SUBG_GLOB_STATUS_RX_INDICATOR_RSSI_LEVEL_RUN_Msk)
                                 >> MR_SUBG_GLOB_STATUS_RX_INDICATOR_RSSI_LEVEL_RUN_Pos);
        if (state != LISTENING) stop();
        char b[32];
        snprintf(b, sizeof b, "%d dBm\n", dbm);
        craft_reply(b);
        return;
    } else {
        craft_reply(help);
        return;
    }
    if (was) stop();
    apply();
    if (was) listen();
    status();
}
