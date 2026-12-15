// SPDX-License-Identifier: Apache-2.0
// The CC26x2's radio in IEEE 802.15.4 mode, for ++radio (common/ieee154.c).
//
// The radio is a processor of its own (the RF core) with its program in ROM. The main core hands it commands through
// a doorbell register, each a structure in RAM; the radio writes the command's status back into it, and received
// frames into a ring of entries in RAM. TI's patch for this mode goes into the radio's RAM at each start. Everything
// is polled: no interrupts. The radio starts at the first ++radio, since it needs the 48 MHz crystal.
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "craft.h"
#include "cc26x2.h"
#include "ieee154.h"
#include "radio154.h"

#include <driverlib/osc.h>
#include <driverlib/rf_common_cmd.h>
#include <driverlib/rf_data_entry.h>
#include <driverlib/rf_ieee_cmd.h>
#include <driverlib/rf_ieee_mailbox.h>
#include <driverlib/rf_mailbox.h>
#include <inc/hw_rfc_dbell.h>
#include <inc/hw_rfc_pwr.h>
#include <rf_patches/rf_patch_cpe_ieee_802_15_4.h>

#define DBELL(reg)  HWREG(RFC_DBELL_BASE + RFC_DBELL_O_##reg)

const char ieee154_hw_error[] = "error: the radio does not answer\n";

// ---- power and the doorbell

static bool running, receiving, listening;
static uint8_t channel = 15;
static uint32_t dropped;
static uint8_t full_seen;               // the radio's own count of lost frames, when last read

static bool wait_for(volatile uint32_t *reg, uint32_t mask, uint32_t ms) {
    uint32_t t = craft_ms();
    while (!(*reg & mask)) if (craft_ms() - t > ms) return false;
    return true;
}

// One command to the radio: the address of its structure, or a direct command's number. The radio's answer, or 0
static uint32_t doorbell(uint32_t command) {
    uint32_t t = craft_ms();
    while (DBELL(CMDR)) if (craft_ms() - t > 10) return 0;
    DBELL(RFACKIFG) = 0;
    __DSB();
    DBELL(CMDR) = command;
    if (!wait_for(&DBELL(RFACKIFG), 1, 10)) return 0;
    DBELL(RFACKIFG) = 0;
    return DBELL(CMDSTA);
}
static bool command(const volatile void *op) { return (doorbell((uint32_t)op) & 0xff) == CMDSTA_Done; }

// An operation's status has one of these bits when it has ended, well or with an error, in all the radio's numberings
#define ENDED 0x0c00
static bool finished(const volatile uint16_t *status, uint32_t ms) {
    uint32_t t = craft_ms();
    while (!(*status & ENDED)) if (craft_ms() - t > ms) return false;
    return true;
}

// The core's clock from the crystal, which the radio's synthesizer needs: the chip's own oscillator is not exact
static bool crystal_on(void) {
    if (OSCClockSourceGet(OSC_SRC_CLK_HF) == OSC_XOSC_HF) return true;
    OSCClockSourceSet(OSC_SRC_CLK_HF, OSC_XOSC_HF);
    uint32_t t = craft_ms();
    while (!OSCHfSourceReady()) if (craft_ms() - t > 50) return false;
    __disable_irq();
    OSCHfSourceSwitch();
    __enable_irq();
    return OSCClockSourceGet(OSC_SRC_CLK_HF) == OSC_XOSC_HF;
}

static void clocks_load(void) {
    HWREG(PRCM_BASE + PRCM_O_CLKLOADCTL) = PRCM_CLKLOADCTL_LOAD;
    while (!(HWREG(PRCM_BASE + PRCM_O_CLKLOADCTL) & PRCM_CLKLOADCTL_LOAD_DONE)) {}
}

void radio154_off(void) {
    running = receiving = false;
    HWREG(PRCM_BASE + PRCM_O_RFCCLKG) = 0;
    clocks_load();
    HWREG(PRCM_BASE + PRCM_O_PDCTL1) &= ~PRCM_PDCTL1_RFC_ON;
    while (HWREG(PRCM_BASE + PRCM_O_PDSTAT1) & PRCM_PDSTAT1_RFC_ON) {}
}

// ---- the commands. The register settings (overrides) and the power codes are those TI gives for this chip's 2.4 GHz
// radio: the DC/DC converter's current when sending, and the receiver's amplifier at its highest trim.

static uint32_t overrides[] = { 0x00f388d3, 0x000f8883, END_OVERRIDE };

// A power code: the amplifier's bias, its gain, and how the bias follows the temperature
#define PA(bias, gain, coefficient) ((uint16_t)((bias) | (gain) << 6 | (coefficient) << 9))
static const struct { int8_t dbm; uint16_t code; } powers[] = {
    { -20, PA(6, 3, 2) }, { -15, PA(10, 3, 3) }, { -10, PA(15, 3, 5) }, { -5, PA(22, 3, 9) }, { 0, PA(19, 1, 20) },
    { 1, PA(22, 1, 20) }, { 2, PA(25, 1, 25) }, { 3, PA(29, 1, 28) }, { 4, PA(35, 1, 39) }, { 5, PA(23, 0, 57) },
};
const char ieee154_hw_powers[] = "-20, -15, -10, -5, 0, 1, 2, 3, 4, 5";

static rfc_CMD_RADIO_SETUP_t setup;
static rfc_CMD_IEEE_RX_t rx;
static rfc_CMD_IEEE_ED_SCAN_t energy;
static rfc_CMD_IEEE_TX_t tx;
static rfc_CMD_SET_TX_POWER_t power;
static uint16_t power_code = PA(19, 1, 20);

// ---- received frames: a ring of entries, each one frame. The radio fills the entries in turn and marks them finished

#define ENTRIES 32
#define ROOM    132                     // length, the frame, its RSSI, its correlation and CRC result
typedef struct __attribute__((aligned(4))) {
    rfc_dataEntryGeneral_t head;        // its last member is the first byte of the data
    uint8_t rest[ROOM - 1];
} entry_t;
static entry_t ring[ENTRIES];
static dataQueue_t queue;
static rfc_ieeeRxOutput_t counts;
static unsigned next;

static void ring_init(void) {
    for (unsigned i = 0; i < ENTRIES; i++) {
        memset(&ring[i], 0, sizeof ring[i].head);
        ring[i].head.pNextEntry = (uint8_t *)&ring[(i + 1) % ENTRIES];
        ring[i].head.config.lenSz = 1;
        ring[i].head.length = ROOM;
    }
    queue.pCurrEntry = (uint8_t *)ring;
    queue.pLastEntry = 0;               // a ring: no last entry
    next = 0;
}

static void drain(bool hand_on) {
    for (unsigned k = 0; k < ENTRIES; k++) {
        entry_t *e = &ring[next];
        if (*(volatile uint8_t *)&e->head.status != DATA_ENTRY_FINISHED) break;
        __DMB();
        const uint8_t *d = (const uint8_t *)e + offsetof(rfc_dataEntryGeneral_t, data);
        int n = d[0] - 2;               // the length counts the RSSI and the CRC result behind the frame
        if (hand_on && n >= 0 && n <= ROOM - 3)
            ieee154_frame(channel, (int8_t)d[1 + n], !(d[2 + n] & 0x80), d + 1, n);
        __DMB();
        *(volatile uint8_t *)&e->head.status = DATA_ENTRY_PENDING;
        next = (next + 1) % ENTRIES;
    }
    uint8_t full = *(volatile uint8_t *)&counts.nRxBufFull;
    dropped += (uint8_t)(full - full_seen);
    full_seen = full;
}

uint32_t ieee154_hw_dropped(void) { return dropped; }

// ---- the radio's start

static bool radio_on(void) {
    if (!crystal_on()) return false;
    radio154_off();
    HWREG(PRCM_BASE + PRCM_O_RFCMODESEL) = RF_MODE_IEEE_15_4;
    HWREG(PRCM_BASE + PRCM_O_PDCTL1) |= PRCM_PDCTL1_RFC_ON;
    while (!(HWREG(PRCM_BASE + PRCM_O_PDSTAT1) & PRCM_PDSTAT1_RFC_ON)) {}
    HWREG(PRCM_BASE + PRCM_O_RFCCLKG) = PRCM_RFCCLKG_CLK_EN;
    clocks_load();
    DBELL(RFCPEIFG) = 0;
    HWREG(RFC_PWR_NONBUF_BASE + RFC_PWR_O_PWMCLKEN) = RFC_PWR_PWMCLKEN_RFC | RFC_PWR_PWMCLKEN_CPE
        | RFC_PWR_PWMCLKEN_CPERAM | RFC_PWR_PWMCLKEN_MDM | RFC_PWR_PWMCLKEN_MDMRAM | RFC_PWR_PWMCLKEN_RFE
        | RFC_PWR_PWMCLKEN_RFERAM | RFC_PWR_PWMCLKEN_RAT | RFC_PWR_PWMCLKEN_PHA | RFC_PWR_PWMCLKEN_FSCA;
    if (!wait_for(&DBELL(RFCPEIFG), IRQ_BOOT_DONE, 20)) return false;

    cleanIeee802154Patch();             // its RAM lost it with the power
    rf_patch_cpe_ieee_802_15_4();

    if ((doorbell(CMDR_DIR_CMD(CMD_PING)) & 0xff) != CMDSTA_Done) return false;
    if ((doorbell(CMDR_DIR_CMD(CMD_START_RAT)) & 0xff) != CMDSTA_Done) return false;    // the radio's timer

    memset(&setup, 0, sizeof setup);
    setup.commandNo = CMD_RADIO_SETUP;
    setup.condition.rule = COND_NEVER;
    setup.mode = 1;                     // IEEE 802.15.4; the rest at 0: both sides of the antenna port, inner bias
    setup.txPower = power_code;
    setup.pRegOverride = overrides;
    if (!command(&setup) || !finished(&setup.status, 20) || setup.status != DONE_OK) return false;
    running = true;
    return true;
}

bool ieee154_hw_ready(void) {
    if (running || radio_on()) return true;
    radio154_off();
    return false;
}

// ---- receiving and the rest

static bool stop(const volatile uint16_t *status) {
    if (!(*status & ENDED)) doorbell(CMDR_DIR_CMD(CMD_ABORT));
    return finished(status, 20);
}

static bool receive(bool on) {
    if (receiving) {
        receiving = false;
        if (!stop(&rx.status)) return false;
        drain(listening);
    }
    if (!on) return true;
    ring_init();
    memset(&counts, 0, sizeof counts);
    full_seen = 0;
    memset(&rx, 0, sizeof rx);
    rx.commandNo = CMD_IEEE_RX;
    rx.condition.rule = COND_NEVER;
    rx.channel = channel;
    rx.rxConfig.bAppendRssi = 1;
    rx.rxConfig.bAppendCorrCrc = 1;
    rx.pRxQ = &queue;
    rx.pOutput = &counts;
    rx.frameFiltOpt.maxFrameVersion = 3;    // no frame filter: every frame, to anyone, of any kind
    rx.frameTypes.bAcceptFt0Beacon = rx.frameTypes.bAcceptFt1Data = rx.frameTypes.bAcceptFt2Ack = 1;
    rx.frameTypes.bAcceptFt3MacCmd = rx.frameTypes.bAcceptFt4Reserved = rx.frameTypes.bAcceptFt5Reserved = 1;
    rx.frameTypes.bAcceptFt6Reserved = rx.frameTypes.bAcceptFt7Reserved = 1;
    rx.ccaRssiThr = -90;
    rx.endTrigger.triggerType = TRIG_NEVER;
    if (!command(&rx)) return false;
    receiving = true;
    return true;
}

bool ieee154_hw_channel(int ch) {
    if (!receive(false)) return false;
    channel = (uint8_t)ch;
    return listening ? receive(true) : true;
}

bool ieee154_hw_listen(bool on) {
    if (on == receiving) { listening = on; return true; }
    if (!receive(on)) return false;
    listening = on;
    return true;
}

// The radio receives without keeping anything, while the main core asks for the signal strength over and over
bool ieee154_hw_energy(int ch, int ms, int *strongest, int *mean) {
    if (!receive(false)) return false;
    memset(&energy, 0, sizeof energy);
    energy.commandNo = CMD_IEEE_ED_SCAN;
    energy.condition.rule = COND_NEVER;
    energy.channel = (uint8_t)ch;
    energy.ccaRssiThr = -90;
    energy.endTrigger.triggerType = TRIG_NEVER;
    if (!command(&energy)) return false;
    int max = -128, sum = 0, n = 0;
    uint32_t t = craft_ms();
    while (craft_ms() - t <= (uint32_t)ms) {
        craft_watchdog();
        if (*(volatile uint16_t *)&energy.status & ENDED) return false;
        int dbm = (int8_t)(doorbell(CMDR_DIR_CMD(CMD_GET_RSSI)) >> 16);
        if (dbm > -127 && dbm < 0) {    // -128: no value yet
            if (dbm > max) max = dbm;
            sum += dbm;
            n++;
        }
        for (volatile int i = 0; i < 200; i++) {}
    }
    if (!stop(&energy.status)) return false;
    *strongest = max;
    *mean = n ? sum / n : -128;
    return listening ? receive(true) : true;
}

bool ieee154_hw_power(int dbm) {
    for (unsigned i = 0; i < sizeof powers / sizeof powers[0]; i++)
        if (powers[i].dbm == dbm) {
            power.commandNo = CMD_SET_TX_POWER;
            power.txPower = powers[i].code;
            if (!command(&power)) return false;
            power_code = power.txPower;
            return true;
        }
    return false;
}

// A frame goes out from under the receiver, which pauses for it: so one that does not listen receives for a moment
bool ieee154_hw_send(const uint8_t *frame, int len) {
    static uint8_t out[125];
    bool was = receiving;
    if (!was && !receive(true)) return false;
    memcpy(out, frame, (size_t)len);
    memset(&tx, 0, sizeof tx);
    tx.commandNo = CMD_IEEE_TX;
    tx.condition.rule = COND_NEVER;
    tx.payloadLen = (uint8_t)len;
    tx.pPayload = out;
    bool ok = command(&tx) && finished(&tx.status, 50) && tx.status == IEEE_DONE_OK;
    if (!was) receive(false);
    return ok;
}

void radio154_poll(void) { if (receiving) drain(listening); }
