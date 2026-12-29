// SPDX-License-Identifier: Apache-2.0
// Sleep (common/sleep.h): Stop 2 with the RAM kept, and Standby. The RTC's wakeup timer ends both.
//
// The watchdog cannot be stopped once it runs, and it runs in both. For a sleep of more than 2.5 s it is slowed to 32 s, which
// takes some milliseconds awake, and a sleep of more than 20 s is made of pieces: the chip wakes for a moment, feeds it
// and sleeps on.
#include "craft.h"
#include "sleep.h"
#include "stm32l4.h"

#define PIECE_S   20u
#define RTC_HZ    32768u                // the clock's count in a second of its own, from the crystal or some 32 kHz without
#define DAY       (86400u * RTC_HZ)
#define DEEP      0x5ee9dee9u           // in the RTC's backup register 0: asleep, what is left in register 1
#define WAKEUP    (1u << 20)            // the wakeup timer's line in the EXTI

static uint32_t hz;                     // what RTC_HZ of its counts really are in a second; 0: not set up yet

static void backup_open(void) {
    RCC->APB1ENR1 |= RCC_APB1ENR1_PWREN | RCC_APB1ENR1_RTCAPBEN;
    (void)RCC->APB1ENR1;
    PWR->CR1 |= PWR_CR1_DBP;
    while (!(PWR->CR1 & PWR_CR1_DBP)) {}
    RTC->WPR = 0xca;
    RTC->WPR = 0x53;
}

// The time of day in counts. The shadow registers are off: read until nothing moved in between
static uint32_t now(void) {
    for (;;) {
        const uint32_t s = RTC->SSR, t = RTC->TR;
        if (s != RTC->SSR || t != RTC->TR) continue;
        const uint32_t h = (t >> 20 & 3) * 10 + (t >> 16 & 15), m = (t >> 12 & 7) * 10 + (t >> 8 & 15), sec = (t >> 4 & 7) * 10 + (t & 15);
        return (h * 3600 + m * 60 + sec) * RTC_HZ + (RTC_HZ - 1 - s);
    }
}
static uint32_t since(uint32_t t) {
    const uint32_t n = now();
    return n >= t ? n - t : n + (DAY - t);
}

static void rtc_init(void) {
    uint32_t source = RCC_BDCR_RTCSEL_1;                            // the chip's own 32 kHz
    backup_open();
    RCC->CSR |= RCC_CSR_LSION;
    while (!(RCC->CSR & RCC_CSR_LSIRDY)) {}
#if CRAFT_LSE
    if ((RCC->BDCR & RCC_BDCR_RTCSEL) == RCC_BDCR_RTCSEL_1) {       // another clock than wanted: only a reset lets it go
        RCC->BDCR |= RCC_BDCR_BDRST;
        RCC->BDCR &= ~RCC_BDCR_BDRST;
    }
    RCC->BDCR |= RCC_BDCR_LSEON;
    for (uint32_t t = craft_ms(); !(RCC->BDCR & RCC_BDCR_LSERDY) && craft_ms() - t < 2000;) {}
    if (RCC->BDCR & RCC_BDCR_LSERDY) source = RCC_BDCR_RTCSEL_0;
#endif
    if ((RCC->BDCR & RCC_BDCR_RTCSEL) != source) {
        if (RCC->BDCR & RCC_BDCR_RTCSEL) {
            const uint32_t lse = RCC->BDCR & RCC_BDCR_LSEON;
            RCC->BDCR |= RCC_BDCR_BDRST;
            RCC->BDCR &= ~RCC_BDCR_BDRST;
            RCC->BDCR |= lse;
        }
        RCC->BDCR |= source;
    }
    RCC->BDCR |= RCC_BDCR_RTCEN;
    backup_open();                                                  // a reset of the domain has locked it again
    // Counting single clocks, so that a sleep can be told to 1/32768 s
    RTC->ISR |= RTC_ISR_INIT;
    while (!(RTC->ISR & RTC_ISR_INITF)) {}
    RTC->PRER = RTC_HZ - 1;
    RTC->PRER = RTC_HZ - 1;
    RTC->TR = 0;
    RTC->CR = RTC_CR_BYPSHAD;
    RTC->ISR &= ~RTC_ISR_INIT;
    while (RTC->ISR & RTC_ISR_INITF) {}
    hz = RTC_HZ;
    if (source == RCC_BDCR_RTCSEL_1) {
        // Chips differ by some percent: counted against the core's clock over 6 ms
        CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
        DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
        uint32_t t = now();
        while (now() == t) {}
        const uint32_t c = DWT->CYCCNT;
        t = now();
        while (since(t) < 200) {}
        hz = (uint32_t)(200ull * L4_CORE_HZ / (DWT->CYCCNT - c));
    }
}

// The wakeup timer, in 16 counts each: 1 to 65536
static void wake_in(uint32_t n) {
    RTC->CR &= ~(RTC_CR_WUTE | RTC_CR_WUTIE);
    while (!(RTC->ISR & RTC_ISR_WUTWF)) {}
    RTC->WUTR = n - 1;
    RTC->CR &= ~RTC_CR_WUCKSEL;
    RTC->ISR = ~(RTC_ISR_WUTF | RTC_ISR_INIT);
    RTC->CR |= RTC_CR_WUTE | RTC_CR_WUTIE;
}

static void watchdog_slow(void) {
    IWDG->KR = 0xcccc;
    IWDG->KR = 0x5555;
    IWDG->PR = 6;                       // 32 s
    IWDG->RLR = 4095;
    while (IWDG->SR & (IWDG_SR_PVU | IWDG_SR_RVU)) {}
    IWDG->KR = 0xaaaa;
}

void RTC_WKUP_IRQHandler(void) {        // its work is done in craft_sleep(), with interrupts off
    RTC->ISR = ~(RTC_ISR_WUTF | RTC_ISR_INIT);
    EXTI->PR1 = WAKEUP;
}

static bool others_wait(void) {         // an interrupt other than the wakeup timer's
    for (unsigned i = 0; i < 3; i++) {
        uint32_t p = NVIC->ISPR[i] & NVIC->ISER[i];
        if (i == RTC_WKUP_IRQn / 32) p &= ~(1u << RTC_WKUP_IRQn % 32);
        if (p) return true;
    }
    return false;
}

uint32_t craft_sleep(uint32_t ms) {
    static uint32_t seen;
    static uint64_t rest;               // of a millisecond, for the next time
    if (seen != l4_edges) {
        seen = l4_edges;
        return 0;
    }
    if (usb_host()) {
        const uint32_t t = craft_ms();
        while (craft_ms() - t < ms && seen == l4_edges) craft_poll();
        seen = l4_edges;
        return craft_ms() - t;
    }
    if (!hz) rtc_init();
    const bool usb = usb_down();
    const uint64_t want = (uint64_t)ms * hz / 1000;
    uint64_t done = 0;
    const bool slow = ms > 2500;
    if (slow) watchdog_slow(); else IWDG->KR = 0xaaaa;
    EXTI->RTSR1 |= WAKEUP;
    EXTI->IMR1 |= WAKEUP;
    NVIC_EnableIRQ(RTC_WKUP_IRQn);
    __disable_irq();                    // what wakes it is handled when the clocks run again
    SysTick->CTRL = 0;
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;
    uint32_t t = now();
    while (seen == l4_edges && want - done >= 32) {                 // an edge may have come on the way here
        const uint64_t left = want - done;
        wake_in(left > PIECE_S * RTC_HZ ? PIECE_S * RTC_HZ / 16 : (uint32_t)left / 16);
        EXTI->PR1 = WAKEUP;
        NVIC_ClearPendingIRQ(RTC_WKUP_IRQn);
        RCC->CFGR |= RCC_CFGR_STOPWUCK;                             // it wakes on the 16 MHz oscillator
        PWR->CR1 = (PWR->CR1 & ~PWR_CR1_LPMS) | PWR_CR1_LPMS_STOP2;
        SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;
        __DSB();
        __WFI();
        __ISB();
        SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk;
        IWDG->KR = 0xaaaa;
        const uint32_t n = since(t);
        done += n;
        t = (t + n) % DAY;
        if (others_wait()) break;
        if (done > want) break;
    }
    RTC->CR &= ~(RTC_CR_WUTE | RTC_CR_WUTIE);
    rest += done * 1000;
    const uint32_t took = (uint32_t)(rest / hz);
    rest %= hz;
    l4_clock_init();
    l4_ms_add(took);
    __enable_irq();
    __ISB();
    seen = l4_edges;
    if (slow) l4_watchdog_init();
    if (usb) usb_init();
    return took;
}

// ---- deep: every piece ends in a start of the chip, which l4_deep_start() looks at before anything else

static void __attribute__((noreturn)) standby(void) {
    const uint32_t left = RTC->BKP1R, most = PIECE_S * RTC_HZ / 16, n = left > most ? most : left;
    RTC->BKP1R = left - n;
    watchdog_slow();
    wake_in(n ? n : 1);
    PWR->CR3 |= PWR_CR3_EIWF;                                       // the RTC wakes it
    PWR->SCR = PWR_SCR_CSBF | PWR_SCR_CWUF;
    PWR->CR1 = (PWR->CR1 & ~PWR_CR1_LPMS) | PWR_CR1_LPMS_STANDBY;
    SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;
    for (;;) {
        __DSB();
        __WFI();
    }
}

void craft_sleep_deep(uint32_t ms) {
    if (!hz) rtc_init();
    usb_down();
    uint64_t n = (uint64_t)ms * hz / 16000;
    if (n > 0xffffffffu) n = 0xffffffffu;
    __disable_irq();
    SysTick->CTRL = 0;
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;
    RTC->BKP0R = DEEP;
    RTC->BKP1R = (uint32_t)n;
    standby();
}

__attribute__((section(".noinit"))) static bool woke;
bool craft_woke(void) { return woke; }

void l4_deep_start(void) {              // before .data and .bss are there
    woke = false;
    RCC->APB1ENR1 |= RCC_APB1ENR1_PWREN | RCC_APB1ENR1_RTCAPBEN;
    (void)RCC->APB1ENR1;
    if (RTC->BKP0R != DEEP) return;
    backup_open();
    if (PWR->SR1 & PWR_SR1_SBF && RTC->ISR & RTC_ISR_WUTF) {        // its time was up, not the reset pin
        if (RTC->BKP1R) standby();
        woke = true;
    }
    PWR->SCR = PWR_SCR_CSBF | PWR_SCR_CWUF;
    RTC->BKP0R = 0;
}
