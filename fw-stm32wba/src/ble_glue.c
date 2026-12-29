// SPDX-License-Identifier: Apache-2.0
// What ST's Bluetooth LE host stack for the STM32WBA asks of the platform (its bleplat.h), and the stack's start and
// background work: ble.c is above it, ll_glue.c (the link layer's own platform) beside it.
//
//   AES-128 and CMAC     in software, for pairing and the keys it derives
//   P-256                on the chip's PKA: the device's public key and the Diffie-Hellman key of LE Secure
//                        Connections; a peer's public key is checked to be on the curve first
//   random numbers       the RNG, through ll_glue.c
//   timers               a few, in milliseconds, run from craft_poll()
//   the bonds            the stack keeps them in a buffer; this file keeps the buffer in the last page of the flash
//
// ST's stack, link layer and their headers are fetched by the build, under ST's licence (craftcore.cmake).
#include <stdbool.h>
#include <string.h>

#include "craft.h"
#include "stm32wba.h"

#include "ble_glue.h"
#define DIVC(x, y) (((x) + (y) - 1) / (y))       // ble_bufsize.h takes it from the application
#include "ll_fw_config.h"
#include "blestack.h"
#include "bleplat.h"
#include "ble_defs.h"

uint32_t ll_glue_random32(void);
bool ll_glue_clocks(void);
void ll_glue_poll(void);

static volatile bool host_due;
void ble_glue_host_due(void) { host_due = true; }

// ---- AES-128 (FIPS 197), encryption only

static const uint8_t SBOX[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

static uint8_t xtime(uint8_t x) { return (uint8_t)(x << 1 ^ (x & 0x80 ? 0x1b : 0)); }

static void aes128(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
    uint8_t k[16], s[16], rcon = 1;
    memcpy(k, key, 16);
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ k[i];
    for (int round = 1; round <= 10; round++) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[i] = SBOX[s[(i + 4 * (i & 3)) & 15]];         // SubBytes and ShiftRows
        if (round < 10)
            for (int c = 0; c < 16; c += 4) {                                          // MixColumns
                const uint8_t a0 = t[c], a1 = t[c + 1], a2 = t[c + 2], a3 = t[c + 3], all = a0 ^ a1 ^ a2 ^ a3;
                t[c] ^= all ^ xtime(a0 ^ a1);
                t[c + 1] ^= all ^ xtime(a1 ^ a2);
                t[c + 2] ^= all ^ xtime(a2 ^ a3);
                t[c + 3] ^= all ^ xtime(a3 ^ a0);
            }
        k[0] ^= SBOX[k[13]] ^ rcon;                                                    // the next round key
        k[1] ^= SBOX[k[14]];
        k[2] ^= SBOX[k[15]];
        k[3] ^= SBOX[k[12]];
        for (int i = 4; i < 16; i++) k[i] ^= k[i - 4];
        rcon = xtime(rcon);
        for (int i = 0; i < 16; i++) s[i] = t[i] ^ k[i];
    }
    memcpy(out, s, 16);
}

void BLEPLAT_AesEcbEncrypt(const uint8_t *key, const uint8_t *input, uint8_t *output) { aes128(key, input, output); }

// AES-CMAC (RFC 4493)
static uint8_t cmac_key[16], cmac_k1[16], cmac_k2[16];

static void shift1(const uint8_t in[16], uint8_t out[16]) {
    const uint8_t carry = in[0] & 0x80;
    for (int i = 0; i < 15; i++) out[i] = (uint8_t)(in[i] << 1 | in[i + 1] >> 7);
    out[15] = (uint8_t)(in[15] << 1 ^ (carry ? 0x87 : 0));
}

void BLEPLAT_AesCmacSetKey(const uint8_t *key) {
    static const uint8_t zero[16];
    uint8_t l[16];
    memcpy(cmac_key, key, 16);
    aes128(cmac_key, zero, l);
    shift1(l, cmac_k1);
    shift1(cmac_k1, cmac_k2);
}

void BLEPLAT_AesCmacCompute(const uint8_t *input, uint32_t length, uint8_t *tag) {
    uint8_t x[16] = { 0 }, y[16];
    const uint32_t blocks = length ? (length + 15) / 16 : 1;
    for (uint32_t b = 0; b < blocks; b++) {
        const uint8_t *m = input + 16 * b;
        if (b + 1 < blocks) {
            for (int i = 0; i < 16; i++) y[i] = x[i] ^ m[i];
        } else {                                                    // the last block: whole, or padded
            const uint32_t n = length - 16 * b;
            for (int i = 0; i < 16; i++) {
                const uint8_t v = (uint32_t)i < n ? m[i] : (uint32_t)i == n ? 0x80 : 0;
                y[i] = x[i] ^ v ^ (n == 16 ? cmac_k1[i] : cmac_k2[i]);
            }
        }
        aes128(cmac_key, y, x);
    }
    memcpy(tag, x, 16);
}

// AES-CCM is for encrypted advertising data, which the line service does not use
int BLEPLAT_AesCcmCrypt(uint8_t mode, const uint8_t *key, uint8_t iv_length, const uint8_t *iv, uint16_t add_length,
                        const uint8_t *add, uint32_t input_length, const uint8_t *input, uint8_t tag_length,
                        uint8_t *tag, uint8_t *output) {
    (void)mode; (void)key; (void)iv_length; (void)iv; (void)add_length; (void)add;
    (void)input_length; (void)input; (void)tag_length; (void)tag; (void)output;
    return BLEPLAT_ERROR;
}

void BLEPLAT_RngGet(uint8_t n, uint32_t *val) {
    while (n--) *val++ = ll_glue_random32();
}

// ---- P-256 on the PKA. Numbers are 32-bit words, the least significant first, as the stack gives them; in the PKA's
// RAM each operand is followed by a 64-bit zero word.

static const uint32_t P256_P[8] = { 0xffffffff, 0xffffffff, 0xffffffff, 0, 0, 0, 1, 0xffffffff };
static const uint32_t P256_B[8] = { 0x27d2604b, 0x3bce3c3e, 0xcc53b0f6, 0x651d06b0, 0x769886bc, 0xb3ebbd55, 0xaa3a93e7, 0x5ac635d8 };
static const uint32_t P256_N[8] = { 0xfc632551, 0xf3b9cac2, 0xa7179e84, 0xbce6faad, 0xffffffff, 0xffffffff, 0, 0xffffffff };
static const uint32_t P256_GX[8] = { 0xd898c296, 0xf4a13945, 0x2deb33a0, 0x77037d81, 0x63a440f2, 0xf8bce6e5, 0xe12c4247, 0x6b17d1f2 };
static const uint32_t P256_GY[8] = { 0x37bf51f5, 0xcbb64068, 0x6b315ece, 0x2bce3357, 0x7c0f9e16, 0x8ee7eb4a, 0xfe1a7f9b, 0x4fe342e2 };
static const uint32_t A_ABS[8] = { 3 };                             // a = -3

#define MODE_MONTGOMERY 0x01
#define MODE_POINT_CHECK 0x28
#define MODE_SCALAR_MUL 0x20
#define PKA_OK 0xd60d

enum { PKA_IDLE, PKA_KEY, PKA_DH };
static uint8_t pka_job;
static bool pka_ok;
static uint32_t pka_result[16];                                     // x, y
static uint32_t r2[8];                                              // the Montgomery parameter R² mod p, once

static volatile uint32_t *ram(uint32_t offset) { return &PKA->RAM[(offset - 0x400) / 4]; }
static void put1(uint32_t offset, uint32_t v) { ram(offset)[0] = v; ram(offset)[1] = 0; }
static void put8(uint32_t offset, const uint32_t *v) {
    volatile uint32_t *r = ram(offset);
    for (int i = 0; i < 8; i++) r[i] = v[i];
    r[8] = r[9] = 0;
}
static void get8(uint32_t offset, uint32_t *v) {
    volatile uint32_t *r = ram(offset);
    for (int i = 0; i < 8; i++) v[i] = r[i];
}

static bool pka_on(void) {
    if (PKA->CR & PKA_CR_EN) return !(PKA->SR & PKA_SR_BUSY);
    RCC->AHB2ENR |= RCC_AHB2ENR_PKAEN;
    (void)RCC->AHB2ENR;
    for (uint32_t t0 = craft_ms(); craft_ms() - t0 < 50;) {         // it clears its RAM first, with the RNG's help
        PKA->CR = PKA_CR_EN;
        if (PKA->SR & PKA_SR_INITOK) return true;
    }
    return false;
}

static void pka_start(uint32_t mode) {
    PKA->CLRFR = PKA_CLRFR_PROCENDFC | PKA_CLRFR_RAMERRFC | PKA_CLRFR_ADDRERRFC | PKA_CLRFR_OPERRFC;
    PKA->CR = PKA_CR_EN | mode << PKA_CR_MODE_Pos | PKA_CR_START;
}

static bool pka_wait(void) {
    for (uint32_t t0 = craft_ms(); craft_ms() - t0 < 500;)
        if (PKA->SR & PKA_SR_PROCENDF) return !(PKA->SR & (PKA_SR_RAMERRF | PKA_SR_ADDRERRF | PKA_SR_OPERRF));
    return false;
}

static void curve(uint32_t prime_at) {
    put1(0x408, 256);
    put1(0x410, 1);
    put8(0x418, A_ABS);
    put8(0x520, P256_B);
    put8(prime_at, P256_P);
}

// A point not on the curve would trip the PKA's tamper guard: each peer's key is checked first, and must be below p
static bool on_curve(const uint32_t *x, const uint32_t *y) {
    if (!r2[7] && !r2[0]) {
        put1(0x408, 256);
        put8(0x1088, P256_P);
        pka_start(MODE_MONTGOMERY);
        if (!pka_wait()) return false;
        get8(0x620, r2);
    }
    curve(0x470);
    put8(0x578, x);
    put8(0x5d0, y);
    put8(0x4c8, r2);
    pka_start(MODE_POINT_CHECK);
    return pka_wait() && ram(0x680)[0] == PKA_OK;
}

static void scalar_mul(const uint32_t *k, const uint32_t *x, const uint32_t *y) {
    put1(0x400, 256);
    curve(0x1088);
    put8(0x12a0, k);
    put8(0x578, x);
    put8(0x470, y);
    put8(0xf88, P256_N);
    pka_start(MODE_SCALAR_MUL);
}

int BLEPLAT_PkaStartP256Key(const uint32_t *private_key) {
    if (pka_job != PKA_IDLE || !pka_on()) return BLEPLAT_BUSY;
    scalar_mul(private_key, P256_GX, P256_GY);
    pka_job = PKA_KEY;
    return BLEPLAT_OK;
}

void BLEPLAT_PkaReadP256Key(uint32_t *public_key) { memcpy(public_key, pka_result, 64); }

int BLEPLAT_PkaStartDhKey(const uint32_t *private_key, const uint32_t *peer_key) {
    if (pka_job != PKA_IDLE || !pka_on()) return BLEPLAT_BUSY;
    if (!on_curve(peer_key, peer_key + 8)) {
        pka_ok = false;                                             // the stack hears of it at its read
        pka_job = PKA_DH;
        PKA->CR = 0;
        return BLEPLAT_OK;
    }
    scalar_mul(private_key, peer_key, peer_key + 8);
    pka_job = PKA_DH;
    return BLEPLAT_OK;
}

int BLEPLAT_PkaReadDhKey(uint32_t *dh_key) {
    if (!pka_ok) return BLEPLAT_EOF;
    memcpy(dh_key, pka_result, 32);
    return BLEPLAT_OK;
}

static void pka_poll(void) {
    if (pka_job == PKA_IDLE) return;
    if (PKA->CR & PKA_CR_EN) {
        if (!(PKA->SR & PKA_SR_PROCENDF)) return;
        pka_ok = !(PKA->SR & (PKA_SR_RAMERRF | PKA_SR_ADDRERRF | PKA_SR_OPERRF)) && ram(0x680)[0] == PKA_OK;
        if (pka_ok) {
            get8(0x578, pka_result);
            get8(0x5d0, pka_result + 8);
        }
        PKA->CR = 0;                                    // off between jobs; its RAM is cleared at the next start
    }
    pka_job = PKA_IDLE;
    BLEPLATCB_PkaComplete();
    host_due = true;
}

// ---- timers, in milliseconds

#define TIMERS 8
static struct { uint16_t id; bool on; uint32_t from, ms; } timer[TIMERS];

uint8_t BLEPLAT_TimerStart(uint16_t id, uint32_t timeout) {
    BLEPLAT_TimerStop(id);
    for (int i = 0; i < TIMERS; i++)
        if (!timer[i].on) {
            timer[i].id = id;
            timer[i].from = craft_ms();
            timer[i].ms = timeout;
            timer[i].on = true;
            return 0;
        }
    return 1;
}

void BLEPLAT_TimerStop(uint16_t id) {
    for (int i = 0; i < TIMERS; i++)
        if (timer[i].on && timer[i].id == id) timer[i].on = false;
}

static void timers_poll(void) {
    for (int i = 0; i < TIMERS; i++)
        if (timer[i].on && craft_ms() - timer[i].from >= timer[i].ms) {
            timer[i].on = false;
            BLEPLATCB_TimerExpiry(timer[i].id);
            host_due = true;
        }
}

// ---- the bonds: the stack's buffer of them, kept in the last flash page while no peer is connected (writing the
// flash stops the core for milliseconds, which a connection would not survive)

#define NVM_WORDS 254                                               // 64-bit words, as ST's examples give the stack
#define NVM_PAGE 0x080fe000u
#define NVM_MARK 0x43424c45u                                        // "ELBC"
static uint64_t nvm[NVM_WORDS];
static bool nvm_dirty;

void BLEPLAT_NvmStore(const uint64_t *ptr, uint16_t size) {
    (void)ptr; (void)size;
    nvm_dirty = true;
}

// The page: a mark, the identity and encryption root keys (random, made once), then the stack's buffer
static uint32_t root_keys[8];
#define NVM_DATA (NVM_PAGE + 16 + sizeof root_keys)

static void nvm_load(void) {
    const volatile uint32_t *f = (const volatile uint32_t *)NVM_PAGE;
    if (f[0] == NVM_MARK && f[1] == NVM_WORDS) {
        memcpy(root_keys, (const void *)(NVM_PAGE + 16), sizeof root_keys);
        memcpy(nvm, (const void *)NVM_DATA, sizeof nvm);
        return;
    }
    for (int i = 0; i < 8; i++) root_keys[i] = ll_glue_random32();
    memset(nvm, 0, sizeof nvm);                                     // nothing kept: an empty buffer
    nvm_dirty = true;
}

const uint8_t *ble_glue_root_keys(void) { return (const uint8_t *)root_keys; }

static bool flash_wait(void) {
    while (FLASH->NSSR & (FLASH_NSSR_BSY | FLASH_NSSR_WDW)) {}
    const bool ok = !(FLASH->NSSR & 0x20fa);
    FLASH->NSSR = 0x20fb;
    return ok;
}

static void flash_quad(uint32_t at, const uint32_t *w) {
    FLASH->NSCR1 = FLASH_NSCR1_PG;
    for (int i = 0; i < 4; i++) ((volatile uint32_t *)at)[i] = w[i];
    flash_wait();
}

static void nvm_save(void) {
    nvm_dirty = false;
    FLASH->NSKEYR = 0x45670123;
    FLASH->NSKEYR = 0xcdef89ab;
    FLASH->NSSR = 0x20fb;
    craft_watchdog();
    const uint32_t page = (NVM_PAGE - 0x08000000u) / 8192;
    FLASH->NSCR1 = FLASH_NSCR1_PER | page << FLASH_NSCR1_PNB_Pos;
    FLASH->NSCR1 |= FLASH_NSCR1_STRT;
    if (flash_wait()) {
        const uint32_t head[4] = { NVM_MARK, NVM_WORDS, 0, 0 };
        flash_quad(NVM_PAGE, head);
        flash_quad(NVM_PAGE + 16, root_keys);
        flash_quad(NVM_PAGE + 32, root_keys + 4);
        for (uint32_t i = 0; i < sizeof nvm / 16; i++) flash_quad(NVM_DATA + 16 * i, (const uint32_t *)nvm + 4 * i);
    }
    FLASH->NSCR1 = FLASH_NSCR1_LOCK;
}

// ---- the stack's events: copied as they come, handed to ble.c from craft_poll()

#define EVENTS 16
static uint8_t events[EVENTS][3 + 255];
static volatile uint32_t ev_head, ev_tail;

uint8_t BLECB_Indication(const uint8_t *data, uint16_t length, const uint8_t *ext_data, uint16_t ext_length) {
    (void)ext_data; (void)ext_length;
    if (data[0] != 0x04) return BLE_STATUS_SUCCESS;                 // an event; ACL data does not come here
    if (ev_head - ev_tail >= EVENTS) return BLE_STATUS_FAILED;
    uint8_t *e = events[ev_head % EVENTS];
    const uint16_t n = length - 1 < sizeof events[0] ? length - 1 : sizeof events[0];
    memcpy(e, data + 1, n);                                         // the code, the length, the parameters
    ev_head++;
    return BLE_STATUS_SUCCESS;
}

// ---- ll_sys_reset(), which the stack calls; the rest of ST's ll_sys_if.c is in ll_glue.c

extern uint8_t ll_intf_cmn_le_select_slp_clk_src(uint8_t source, uint16_t *freq);
extern uint8_t ll_intf_le_set_sleep_clock_accuracy(uint8_t sca);
extern uint8_t ll_intf_cmn_le_set_rco_clbr_evnt_params(uint8_t duration, uint32_t period_ms);
bool ll_glue_sleep_clock_is_lse(void);

void ll_sys_reset(void) {
    uint16_t hz;
    const bool lse = ll_glue_sleep_clock_is_lse();
    ll_intf_cmn_le_select_slp_clk_src(lse ? 2u /* RTC_SLPTMR */ : 1u /* RCO_SLPTMR */, &hz);
    ll_intf_le_set_sleep_clock_accuracy(0);                         // 251 to 500 ppm: ST's default for either
    if (!lse) ll_intf_cmn_le_set_rco_clbr_evnt_params(24, 15000);  // the LSI calibrated every 15 s, as ST does
}

void BLEPLAT_Init(void) {}

// ---- the start

#define LINKS 1                                                     // one peer at a time, as on the other boards
#define STATE_MACHINES 1
#define MTU 251
#define OPTIONS 0
#define SERVICES (BLE_DEFAULT_NUM_GATT_SERVICES + 1)
#define ATTRIBUTES (BLE_DEFAULT_NUM_GATT_ATTRIBUTES(OPTIONS, 0) + 7)            // 3 characteristics, values, a CCCD
#define VALUES (BLE_DEFAULT_ATT_VALUE_ARRAY_SIZE(OPTIONS, LINKS, 24) + 3 * 19 + 2 * 244 + 64 + 2 * LINKS)
#define MBLOCKS (BLE_MBLOCKS_CALC(BLE_DEFAULT_PREP_WRITE_LIST_SIZE, MTU, LINKS) + 0x15)
#define DYN_SIZE BLE_TOTAL_BUFFER_SIZE(LINKS, MBLOCKS, 0)
#define GATT_SIZE BLE_TOTAL_BUFFER_SIZE_GATT(ATTRIBUTES, SERVICES, VALUES)
#define LL_SIZE BLE_LL_BUFFER_SIZE(STATE_MACHINES, OPTIONS, 0)
#define EVENT_FIFO 512

static uint32_t host_buffer[(DYN_SIZE + 3) / 4], gatt_buffer[(GATT_SIZE + 3) / 4], ll_buffer[(LL_SIZE + 3) / 4];
static uint16_t event_fifo[EVENT_FIFO / 2];

uint8_t ble_glue_start(void) {
    if (!ll_glue_clocks()) return 0xff;
    nvm_load();
    const BleStack_init_t init = {
        .bleStartRamAddress = (uint8_t *)host_buffer, .total_buffer_size = DYN_SIZE,
        .nvm_cache_buffer = nvm, .nvm_cache_max_size = NVM_WORDS, .nvm_cache_size = NVM_WORDS - 1,
        .bleStartRamAddress_GATT = (uint8_t *)gatt_buffer, .total_buffer_size_GATT = GATT_SIZE,
        .host_event_fifo_buffer = event_fifo, .host_event_fifo_buffer_size = EVENT_FIFO / 2,
        .ll_buffer = (uint8_t *)ll_buffer, .ll_buffer_size = LL_SIZE, .ll_sm_num = STATE_MACHINES,
        .numAttrRecord = ATTRIBUTES, .numAttrServ = SERVICES, .attrValueArrSize = VALUES,
        .numOfLinks = LINKS, .prWriteListSize = BLE_DEFAULT_PREP_WRITE_LIST_SIZE, .mblockCount = MBLOCKS,
        .attMtu = MTU, .max_coc_mps = 23, .options = OPTIONS,
    };
    const uint8_t status = BleStack_Init(&init);
    host_due = true;
    return status;
}

bool ble_glue_event(uint8_t **e) {
    if (ev_tail == ev_head) return false;
    *e = events[ev_tail % EVENTS];
    return true;
}
void ble_glue_event_done(void) { ev_tail++; }

void ble_glue_poll(bool connected) {
    ll_glue_poll();
    pka_poll();
    timers_poll();
    if (host_due) {
        host_due = false;
        if (BleStack_Process() == 0) host_due = true;              // it has more to do
    }
    if (nvm_dirty && !connected) nvm_save();
}
