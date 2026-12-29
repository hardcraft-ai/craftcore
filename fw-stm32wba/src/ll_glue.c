// SPDX-License-Identifier: Apache-2.0
// What ST's link layer library for the STM32WBA radio asks of the platform (radio154.c or ble_glue.c is above it):
// the radio's clocks, its two interrupts, critical sections, random numbers, the chip's identity, and its background
// work, which craft_poll() runs.
//
// The library and the ST sources that sit between it and this file are fetched by the build, under ST's licence
// (craftcore.cmake). Their prototypes are written here again rather than taken from their headers, so that this file
// builds on its own.
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "craft.h"
#include "stm32wba.h"

// The radio's own interrupt runs its timing at the top priority. The library asks for a second, lower one for the rest
// of its work, on an interrupt the chip has spare: HASH, which craftcore does not use.
#define RADIO_PRIO      0u
#define RADIO_PRIO_IDLE 5u              // while no radio event runs: only the sleep timer
#define LOW_IRQn        HASH_IRQn
#define LOW_PRIO        15u

// The library's kinds of interrupt in Enable/DisableSpecificIRQ (bsp.h)
#define LL_HIGH_ISR_ONLY 0x01u
#define LL_LOW_ISR_ONLY  0x02u
#define SYS_LOW_ISR      0x04u

static void (*radio_cb)(void), (*low_cb)(void);
static volatile bool low_again;         // asked again at the high priority while it ran
static volatile bool bg_due;

// ---- the oscillators the radio needs: HSE32 for itself, a 32 kHz clock for its sleep timer

#define HSE_TRIM 0x0cu                  // the load capacitors, as ST's examples set when the chip has no value of its own

bool ll_glue_clocks(void) {
    RCC->ECSCR1 = (RCC->ECSCR1 & ~RCC_ECSCR1_HSETRIM) | HSE_TRIM << RCC_ECSCR1_HSETRIM_Pos;
    RCC->CR |= RCC_CR_HSEON;
    for (uint32_t t = craft_ms(); !(RCC->CR & RCC_CR_HSERDY);) if (craft_ms() - t > 100) return false;

    // The sleep timer: from the 32.768 kHz crystal when the board has one, else from the chip's own LSI
    PWR->DBPR |= PWR_DBPR_DBP;
    uint32_t source = 1u;               // LSE
    if (!(RCC->BDCR1 & RCC_BDCR1_LSERDY)) {
        RCC->BDCR1 |= RCC_BDCR1_LSEON;
        for (uint32_t t = craft_ms(); !(RCC->BDCR1 & RCC_BDCR1_LSERDY);)
            if (craft_ms() - t > 2000) { source = 2u; break; }
    }
    if (source == 2u) {
        RCC->BDCR1 &= ~RCC_BDCR1_LSEON;
        RCC->BDCR1 |= RCC_BDCR1_LSI1ON;
        while (!(RCC->BDCR1 & RCC_BDCR1_LSI1RDY)) {}
    } else {
        RCC->BDCR1 |= RCC_BDCR1_LSESYSEN;
        while (!(RCC->BDCR1 & RCC_BDCR1_LSESYSRDY)) {}
    }
    RCC->BDCR1 = (RCC->BDCR1 & ~RCC_BDCR1_RADIOSTSEL) | source << RCC_BDCR1_RADIOSTSEL_Pos;

    // The random numbers come from the RNG, on the 32 kHz clock (its reset choice is LSE)
    if (source == 2u) RCC->CCIPR2 = (RCC->CCIPR2 & ~RCC_CCIPR2_RNGSEL) | 1u << RCC_CCIPR2_RNGSEL_Pos;
    RCC->AHB2ENR |= RCC_AHB2ENR_RNGEN;
    (void)RCC->AHB2ENR;
    RNG->CR |= RNG_CR_RNGEN;
    return true;
}

bool ll_glue_sleep_clock_is_lse(void) { return (RCC->BDCR1 & RCC_BDCR1_RADIOSTSEL) == 1u << RCC_BDCR1_RADIOSTSEL_Pos; }

uint32_t ll_glue_random32(void) {
    for (uint32_t tries = 0; tries < 100000; tries++) {
        if (RNG->SR & (RNG_SR_SECS | RNG_SR_CECS)) {           // a seed error: start the generator again
            RNG->CR &= ~RNG_CR_RNGEN;
            RNG->SR = 0;
            RNG->CR |= RNG_CR_RNGEN;
        }
        if (RNG->SR & RNG_SR_DRDY) return RNG->DR;
    }
    return SysTick->VAL ^ craft_ms();   // never seen; better a weak number than a hang
}

// ---- the library's platform calls (linklayer_plat.h)

void LINKLAYER_PLAT_ClockInit(void) {
    RCC->AHB5ENR |= RCC_AHB5ENR_RADIOEN;
    (void)RCC->AHB5ENR;
}

void LINKLAYER_PLAT_Assert(uint8_t condition) { (void)condition; }

void LINKLAYER_PLAT_AclkCtrl(uint8_t enable) {
    if (enable) {
        while (!(RCC->CR & RCC_CR_HSERDY)) {}
        RCC->RADIOENR |= RCC_RADIOENR_BBCLKEN;
    } else {
        RCC->RADIOENR &= ~RCC_RADIOENR_BBCLKEN;
    }
}

// The core does not sleep in craftcore: the radio's bus clock never stops under it
void LINKLAYER_PLAT_NotifyWFIEnter(void) {}
void LINKLAYER_PLAT_NotifyWFIExit(void) {}
void LINKLAYER_PLAT_WaitHclkRdy(void) {}

void LINKLAYER_PLAT_GetRNG(uint8_t *out, uint32_t len) {
    while (len) {
        uint32_t r = ll_glue_random32();
        uint32_t n = len < 4 ? len : 4;
        memcpy(out, &r, n);
        out += n;
        len -= n;
    }
}

void LINKLAYER_PLAT_SetupRadioIT(void (*cb)()) {
    radio_cb = cb;
    NVIC_SetPriority(RADIO_IRQn, RADIO_PRIO);
    NVIC_EnableIRQ(RADIO_IRQn);
}

void LINKLAYER_PLAT_SetupSwLowIT(void (*cb)()) {
    low_cb = cb;
    NVIC_SetPriority(LOW_IRQn, LOW_PRIO);
    NVIC_EnableIRQ(LOW_IRQn);
}

// priority 0: its usual low one; otherwise just under the radio's
void LINKLAYER_PLAT_TriggerSwLowIT(uint8_t priority) {
    if (!NVIC_GetActive(LOW_IRQn)) NVIC_SetPriority(LOW_IRQn, priority ? RADIO_PRIO_IDLE : LOW_PRIO);
    else if (priority) low_again = true;
    NVIC_SetPendingIRQ(LOW_IRQn);
}

void RADIO_IRQHandler(void) {
    if (radio_cb) radio_cb();
    RCC->RADIOENR &= ~RCC_RADIOENR_STRADIOCLKON;    // the sleep timer's wake-up asked for the bus clock: done with it
    __ISB();
}

void HASH_IRQHandler(void) {
    NVIC_DisableIRQ(LOW_IRQn);
    if (low_cb) low_cb();
    if (low_again) {
        NVIC_SetPriority(LOW_IRQn, RADIO_PRIO_IDLE);
        low_again = false;
    }
    NVIC_EnableIRQ(LOW_IRQn);
}

// Critical sections, nested
static uint32_t primask, depth;
void LINKLAYER_PLAT_DisableIRQ(void) {
    uint32_t m = __get_PRIMASK();
    __disable_irq();
    if (!depth++) primask = m;
}
void LINKLAYER_PLAT_EnableIRQ(void) {
    if (depth && !--depth) __set_PRIMASK(primask);
}

static int high_off, low_off, sys_off;
static uint32_t basepri;
void LINKLAYER_PLAT_DisableSpecificIRQ(uint8_t kind) {
    if (kind & LL_HIGH_ISR_ONLY && ++high_off == 1) NVIC_DisableIRQ(RADIO_IRQn);
    if (kind & LL_LOW_ISR_ONLY && ++low_off == 1) NVIC_DisableIRQ(LOW_IRQn);
    if (kind & SYS_LOW_ISR && ++sys_off == 1) {
        basepri = __get_BASEPRI();
        __set_BASEPRI_MAX(RADIO_PRIO_IDLE << (8 - __NVIC_PRIO_BITS));
    }
}
void LINKLAYER_PLAT_EnableSpecificIRQ(uint8_t kind) {
    if (kind & LL_HIGH_ISR_ONLY && --high_off == 0) NVIC_EnableIRQ(RADIO_IRQn);
    if (kind & LL_LOW_ISR_ONLY && --low_off == 0) NVIC_EnableIRQ(LOW_IRQn);
    if (kind & SYS_LOW_ISR && --sys_off == 0) __set_BASEPRI(basepri);
}

void LINKLAYER_PLAT_EnableRadioIT(void) { NVIC_EnableIRQ(RADIO_IRQn); }
void LINKLAYER_PLAT_DisableRadioIT(void) { NVIC_DisableIRQ(RADIO_IRQn); }

void LINKLAYER_PLAT_StartRadioEvt(void) {
    RCC->AHB5SMENR |= RCC_AHB5SMENR_RADIOSMEN;
    NVIC_SetPriority(RADIO_IRQn, RADIO_PRIO);
}
void LINKLAYER_PLAT_StopRadioEvt(void) {
    RCC->AHB5SMENR &= ~RCC_AHB5SMENR_RADIOSMEN;
    NVIC_SetPriority(RADIO_IRQn, RADIO_PRIO_IDLE);
}

// The core already runs from a PLL far above what calibrating the sleep timer's LSI needs
void LINKLAYER_PLAT_RCOStartClbr(void) {}
void LINKLAYER_PLAT_RCOStopClbr(void) {}
void LINKLAYER_PLAT_RequestTemperature(void) {}
void LINKLAYER_PLAT_PhyStartClbr(void) {}
void LINKLAYER_PLAT_PhyStopClbr(void) {}
struct Evnt_timing_s;
void LINKLAYER_PLAT_SCHLDR_TIMING_UPDATE_NOT(struct Evnt_timing_s *t) { (void)t; }

// The chip's 64-bit unique number: ST's company number and the device's own
uint32_t LINKLAYER_PLAT_GetSTCompanyID(void) { return ((const volatile uint32_t *)UID64_BASE)[1] >> 8 & 0xffffffu; }
uint32_t LINKLAYER_PLAT_GetUDN(void) { return ((const volatile uint32_t *)UID64_BASE)[0]; }

void LINKLAYER_DEBUG_SIGNAL_SET(int signal) { (void)signal; }
void LINKLAYER_DEBUG_SIGNAL_RESET(int signal) { (void)signal; }
void LINKLAYER_DEBUG_SIGNAL_TOGGLE(int signal) { (void)signal; }

// ---- what an application gives the library (ST's ll_sys_if.c, in its examples)

extern void ll_sys_bg_process(void);
extern int ll_intf_cmn_config_ll_ctx_params(uint8_t use_low_isr, uint8_t next_event_from_isr);
extern uint8_t ll_intf_cmn_le_select_slp_clk_src(uint8_t source, uint16_t *freq);
extern uint8_t ll_intf_cmn_select_tx_power_table(uint8_t table);

void ll_sys_bg_process_init(void) {}
void ll_sys_schedule_bg_process(void) { bg_due = true; }
void ll_sys_schedule_bg_process_isr(void) { bg_due = true; }

void ll_sys_config_params(void) {
    ll_intf_cmn_config_ll_ctx_params(1, 1);         // its low interrupt in use; the next event scheduled from it
    uint16_t hz;
    ll_intf_cmn_le_select_slp_clk_src(ll_glue_sleep_clock_is_lse() ? 2u /* RTC_SLPTMR */ : 1u /* RCO_SLPTMR */, &hz);
    ll_intf_cmn_select_tx_power_table(0);
}

#ifdef CRAFT_BLE
void ble_glue_host_due(void);
void HostStack_Process(void) { ble_glue_host_due(); }      // the link layer has work for the host stack above it
#else
void HostStack_Process(void) {}         // no Bluetooth host above it
void mac_destroy(void) {}               // nor ST's MAC
#endif

void ll_glue_poll(void) {
    while (bg_due) {
        bg_due = false;
        ll_sys_bg_process();
    }
}
