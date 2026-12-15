// SPDX-License-Identifier: Apache-2.0
// What Silicon Labs' radio library (RAIL) asks of the firmware around it on a SiMG301, for radio154.c: critical
// sections, clocks, the crystal's tuning, and the chip's own calibration data, which the Secure Engine hands out.
// In Silicon Labs' SDK these come from a dozen of its parts; here each is what the radio needs of it and no more.
// Their types are the library's: an enumeration there takes the smallest integer that holds it.
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "craft.h"
#include "efr32.h"
#include "rail_glue.h"

#define OK    0u                        // sl_status_t
#define FAIL  1u

// ---- critical sections: all interrupts off; the radio holds them for microseconds

uint32_t CORE_EnterCritical(void) { uint32_t was = __get_PRIMASK(); __disable_irq(); return was; }
void CORE_ExitCritical(uint32_t was) { if (!was) __enable_irq(); }
uint32_t CORE_EnterAtomic(void) { return CORE_EnterCritical(); }
void CORE_ExitAtomic(uint32_t was) { CORE_ExitCritical(was); }

// ---- clocks. A bus clock is named by the address of a word: here the register's number in bit 8, the bit below it

#define CRYSTAL_HZ 38400000u
const uint32_t SL_BUS_CLOCK_GPIO_VALUE = _CMU_CLKEN0_GPIO_SHIFT;
const uint32_t SL_BUS_CLOCK_PRS_VALUE = _CMU_CLKEN0_PRS_SHIFT;
uint32_t sl_clock_manager_enable_bus_clock(const uint32_t *clock) {
    CMU->CLKEN0_SET = 1u << *clock;
    return OK;
}
uint32_t SystemHFXOClockGet(void) { return CRYSTAL_HZ; }
uint32_t SystemHFRCODPLLClockGet(void) { return 38000000; }
// Only asked for the low-frequency timer's, to keep time over a sleep, which this firmware does not do
uint32_t sl_clock_manager_get_clock_branch_frequency(uint8_t branch, uint32_t *hz) {
    (void)branch;
    *hz = 32768;
    return OK;
}
uint32_t sl_sleeptimer_get_tick_count(void) { return (uint32_t)(craft_ms() * 32768ull / 1000); }

// ---- the 38.4 MHz crystal. Its first start finds the current it needs (a millisecond or two); it then runs when
// the radio asks for it. The core stays on the chip's own oscillator.

static bool crystal_wait(uint32_t mask, uint32_t want) {
    uint32_t t = craft_ms();
    while ((HFXO0->STATUS & mask) != want) if (craft_ms() - t > 100) return false;
    return true;
}

static void crystal_tuning(uint32_t ctune) {
    HFXO0->XTALCTRL = (HFXO0->XTALCTRL & ~(_HFXO_XTALCTRL_CTUNEXIANA_MASK | _HFXO_XTALCTRL_CTUNEXOANA_MASK))
        | ctune << _HFXO_XTALCTRL_CTUNEXIANA_SHIFT | ctune << _HFXO_XTALCTRL_CTUNEXOANA_SHIFT;
}

bool rail_glue_crystal(uint32_t ctune) {
    const uint32_t up = HFXO_STATUS_RDY | HFXO_STATUS_COREBIASOPTRDY | HFXO_STATUS_ENS;
    CMU->CLKEN0_SET = CMU_CLKEN0_HFXO0 | CMU_CLKEN0_SYSCFG;
    HFXO0->LOCK = HFXO_LOCK_LOCKKEY_UNLOCK;
    HFXO0->CTRL_SET = HFXO_CTRL_DISONDEMAND;
    HFXO0->CTRL_CLR = HFXO_CTRL_FORCEEN;
    if (!crystal_wait(HFXO_STATUS_ENS | HFXO_STATUS_SYNCBUSY, 0)) return false;
    HFXO0->XTALCFG = (HFXO0->XTALCFG & ~(_HFXO_XTALCFG_TIMEOUTCBLSB_MASK | _HFXO_XTALCFG_TIMEOUTSTEADY_MASK
                                         | _HFXO_XTALCFG_CTUNEXISTARTUP_MASK | _HFXO_XTALCFG_CTUNEXOSTARTUP_MASK))
        | HFXO_XTALCFG_TIMEOUTCBLSB_T416US | HFXO_XTALCFG_TIMEOUTSTEADY_T833US;
    HFXO0->XTALCTRL_CLR = HFXO_XTALCTRL_SKIPCOREBIASOPT;
    crystal_tuning(ctune);
    HFXO0->CFG_CLR = _HFXO_CFG_MODE_MASK | _HFXO_CFG_ENXIDCBIASANA_MASK;    // a crystal
    HFXO0->CTRL_SET = HFXO_CTRL_FORCEEN;
    if (!crystal_wait(up, up)) return false;
    HFXO0->XTALCFG = (HFXO0->XTALCFG & ~_HFXO_XTALCFG_TIMEOUTSTEADY_MASK) | HFXO_XTALCFG_TIMEOUTSTEADY_T83US;
    HFXO0->XTALCTRL_SET = HFXO_XTALCTRL_SKIPCOREBIASOPT;
    HFXO0->CTRL_CLR = HFXO_CTRL_FORCEEN | HFXO_CTRL_DISONDEMAND;
    return true;
}

uint32_t slx_clock_manager_hfxo_get_ctune(uint32_t *ctune) {
    *ctune = (HFXO0->XTALCTRL & _HFXO_XTALCTRL_CTUNEXIANA_MASK) >> _HFXO_XTALCTRL_CTUNEXIANA_SHIFT;
    return OK;
}
uint32_t slx_clock_manager_hfxo_calibrate_ctune(uint32_t ctune) {
    if (ctune > _HFXO_XTALCTRL_CTUNEXIANA_MASK >> _HFXO_XTALCTRL_CTUNEXIANA_SHIFT) return FAIL;
    crystal_tuning(ctune);
    return OK;
}

// ---- the chip's calibration data, from the Secure Engine: one command with its answer put at a given address

#define READ_DATA   0x43300000u
#define LAST        ((void *)1)
#define ALIGNED     (1u << 29)

static uint32_t engine_read(uint32_t command, uint32_t p0, uint32_t p1, unsigned params, void *to, uint32_t bytes) {
    struct { void *data; void *next; uint32_t length; } out = { to, LAST, bytes | ALIGNED };
    SEMAILBOX_HOST_TypeDef *box = SEMAILBOX_HOST;
    CMU->CLKEN1_SET = CMU_CLKEN1_SEMAILBOXHOST;
    __DSB();
    box->TX_HEADER = 4 * (5 + params);
    const uint32_t message[] = { 0, command, 0, (uint32_t)&out, p0, p1 };
    for (unsigned i = 0; i < 4 + params; i++) box->FIFO = message[i];
    uint32_t t = craft_ms();
    while (!(box->RX_STATUS & SEMAILBOX_RX_STATUS_RXINT)) if (craft_ms() - t > 200) return FAIL;
    uint32_t answer = box->RX_HEADER;
    (void)box->FIFO;
    __DSB();
    return (answer >> 16) & 15 ? FAIL : OK;
}

uint32_t sl_se_init(void) { return OK; }
uint32_t sl_se_init_command_context(void *context) { (void)context; return OK; }
uint32_t sli_se_device_data_read_word(void *context, uint8_t section, uint32_t offset, uint32_t *to) {
    (void)context;
    return engine_read(READ_DATA | (uint32_t)section << 8 | 2, offset, 0, 1, to, 4);
}
uint32_t sli_se_device_data_read_chunk(void *context, uint8_t section, uint32_t offset, size_t bytes, void *to) {
    (void)context;
    return engine_read(READ_DATA | (uint32_t)section << 8 | 1, offset, bytes, 2, to, bytes);
}

// ---- the chip's revision

void sl_hal_system_get_chip_revision(struct chip_revision *r) {
    CMU->CLKEN0_SET = CMU_CLKEN0_SYSCFG;
    uint32_t v = SYSCFG->CHIPREV;
    r->minor = (uint8_t)((v & _SYSCFG_CHIPREV_MINOR_MASK) >> _SYSCFG_CHIPREV_MINOR_SHIFT);
    r->major = (uint8_t)((v & _SYSCFG_CHIPREV_MAJOR_MASK) >> _SYSCFG_CHIPREV_MAJOR_SHIFT);
}

// ---- pins, for the library's packet trace output, which is not used here

uint32_t sl_gpio_set_pin(const void *pin) { (void)pin; return FAIL; }
uint32_t sl_gpio_clear_pin(const void *pin) { (void)pin; return FAIL; }
uint32_t sl_gpio_set_pin_mode(const void *pin, uint8_t mode, bool high) { (void)pin; (void)mode; (void)high; return FAIL; }
