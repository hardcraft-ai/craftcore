// SPDX-License-Identifier: Apache-2.0
// The STM32H5's Ethernet (a 10/100 MAC with its own DMA) with a PHY on RMII, and lwIP on it. No interrupts: the DMA
// fills a ring of buffers, and the main loop takes the frames out of it. The PHY is asked only for what every PHY
// has (IEEE 802.3's registers 0 to 5), so another than the Nucleo's LAN8742A works too.
#include "eth.h"

#include <stdio.h>
#include <string.h>

#include "craft.h"
#include "hal.h"
#include "id.h"
#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/init.h"
#include "lwip/timeouts.h"
#include "netline.h"
#include "platform.h"
#include "stm32h5.h"

// REF_CLK, MDIO, CRS_DV, MDC, RXD0, RXD1, TXD1, TX_EN, TXD0: where the NUCLEO-H563ZI has them, all on function 11
static const uint8_t pins[] = { PA(1), PA(2), PA(7), PC(1), PC(4), PC(5), PB(15), PG(11), PG(13) };

bool eth_pin(int pin) {
    for (size_t i = 0; i < sizeof pins; i++) if (pins[i] == pin) return true;
    return false;
}

// ---- the DMA's rings

#define RX_N 16
#define TX_N 8
#define FRAME 1536u

typedef struct { volatile uint32_t w0, w1, w2, w3; } desc_t;
#define OWN     (1u << 31)              // the DMA's, until it is done with it
#define RX_BUF1 (1u << 24)
#define FIRST   (1u << 29)
#define LAST    (1u << 28)
#define RX_BAD  (1u << 15)
#define LENGTH  0x7fffu

static desc_t rx[RX_N] __attribute__((aligned(16))), tx[TX_N] __attribute__((aligned(16)));
static uint8_t rx_buf[RX_N][FRAME] __attribute__((aligned(4))), tx_buf[TX_N][FRAME] __attribute__((aligned(4)));
static unsigned rx_at, tx_at;

static struct netif nif;
static const char *trouble;             // why there is no network at all
static int phy = -1;
static bool fast, full;
static uint32_t link_at;

uint32_t craft_random(void) {
    static bool on;
    if (!on) {
        RCC->CR |= RCC_CR_HSI48ON;
        while (!(RCC->CR & RCC_CR_HSI48RDY)) {}
        RCC->AHB2ENR |= RCC_AHB2ENR_RNGEN;
        (void)RCC->AHB2ENR;
        RNG->CR |= RNG_CR_RNGEN;
        on = true;
    }
    const uint32_t t = craft_ms();
    while (!(RNG->SR & RNG_SR_DRDY)) if (craft_ms() - t > 10) return SysTick->VAL * 2654435761u ^ t;
    return RNG->DR;
}

// ---- the PHY's registers

static bool mdio_wait(void) {
    const uint32_t t = craft_ms();
    while (ETH->MACMDIOAR & ETH_MACMDIOAR_MB) if (craft_ms() - t > 5) return false;
    return true;
}
static void mdio_go(int at, int reg, uint32_t op) {
    // 250 MHz / 124: the PHY's clock may be 2.5 MHz at the most
    ETH->MACMDIOAR = (uint32_t)at << ETH_MACMDIOAR_PA_Pos | (uint32_t)reg << ETH_MACMDIOAR_RDA_Pos
                   | 5u << ETH_MACMDIOAR_CR_Pos | op << ETH_MACMDIOAR_MOC_Pos | ETH_MACMDIOAR_MB;
}
static uint16_t mdio_read(int at, int reg) {
    if (!mdio_wait()) return 0xffff;
    mdio_go(at, reg, 3);
    return mdio_wait() ? (uint16_t)ETH->MACMDIODR : 0xffff;
}
static void mdio_write(int at, int reg, uint16_t v) {
    if (!mdio_wait()) return;
    ETH->MACMDIODR = v;
    mdio_go(at, reg, 1);
    mdio_wait();
}

// ---- frames

static err_t frame_out(struct netif *n, struct pbuf *p) {
    (void)n;
    desc_t *const d = &tx[tx_at];
    if (p->tot_len > FRAME) return ERR_BUF;
    const uint32_t t = craft_ms();
    while (d->w3 & OWN) if (craft_ms() - t > 5) return ERR_BUF;     // a full frame takes 0.12 ms at 100 Mbit/s
    pbuf_copy_partial(p, tx_buf[tx_at], p->tot_len, 0);
    d->w0 = (uint32_t)tx_buf[tx_at];
    d->w1 = 0;
    d->w2 = p->tot_len;
    __DSB();
    d->w3 = OWN | FIRST | LAST | p->tot_len;
    __DSB();
    tx_at = (tx_at + 1) % TX_N;
    ETH->DMACTDTPR = (uint32_t)&tx[tx_at];
    return ERR_OK;
}

static void rx_give(unsigned i) {
    rx[i].w0 = (uint32_t)rx_buf[i];
    rx[i].w1 = rx[i].w2 = 0;
    __DSB();
    rx[i].w3 = OWN | RX_BUF1;
}

static void frames_in(void) {
    for (int n = 0; n < RX_N && !(rx[rx_at].w3 & OWN); n++) {
        const uint32_t s = rx[rx_at].w3, len = s & LENGTH;
        if ((s & (FIRST | LAST | RX_BAD)) == (FIRST | LAST) && len <= FRAME) {
            struct pbuf *const p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
            if (p) {
                pbuf_take(p, rx_buf[rx_at], (u16_t)len);
                if (nif.input(p, &nif) != ERR_OK) pbuf_free(p);
            }
        }
        rx_give(rx_at);
        rx_at = (rx_at + 1) % RX_N;
        __DSB();
        // A tail no descriptor stands at: the DMA goes by the owner's bit alone, and this wakes it when it ran out
        ETH->DMACRDTPR = (uint32_t)&rx[RX_N];
    }
}

// ---- the link

static void link_poll(void) {
    if (craft_ms() - link_at < 200) return;
    link_at = craft_ms();
    const uint16_t s = mdio_read(phy, 1);                           // a link that was lost meanwhile reads as down once
    const bool up = s != 0xffff && (s & 0x24) == 0x24;              // the link, and the speed agreed on
    if (up == netif_is_link_up(&nif)) return;
    if (!up) {
        netif_set_link_down(&nif);
        return;
    }
    const uint16_t both = mdio_read(phy, 4) & mdio_read(phy, 5);
    fast = both & 0x180;
    full = fast ? both & 0x100 : both & 0x40;
    ETH->MACCR = (ETH->MACCR & ~(ETH_MACCR_FES | ETH_MACCR_DM)) | (fast ? ETH_MACCR_FES : 0) | (full ? ETH_MACCR_DM : 0);
    netif_set_link_up(&nif);
}

static bool mac_start(void) {
    for (size_t i = 0; i < sizeof pins; i++) h5_pin_function(pins[i], 11);
    RCC->APB3ENR |= RCC_APB3ENR_SBSEN;
    (void)RCC->APB3ENR;
    SBS->PMCR = (SBS->PMCR & ~SBS_PMCR_ETH_SEL_PHY) | SBS_PMCR_ETH_SEL_PHY_2;       // RMII, chosen before the clocks
    (void)SBS->PMCR;
    RCC->AHB1ENR |= RCC_AHB1ENR_ETHEN | RCC_AHB1ENR_ETHTXEN | RCC_AHB1ENR_ETHRXEN;
    (void)RCC->AHB1ENR;
    RCC->AHB1RSTR |= RCC_AHB1RSTR_ETHRST;
    (void)RCC->AHB1RSTR;
    RCC->AHB1RSTR &= ~RCC_AHB1RSTR_ETHRST;
    (void)RCC->AHB1RSTR;

    // The DMA's reset ends only when the PHY's 50 MHz runs
    ETH->DMAMR |= ETH_DMAMR_SWR;
    const uint32_t t = craft_ms();
    while (ETH->DMAMR & ETH_DMAMR_SWR) {
        if (craft_ms() - t > 100) {
            trouble = "no clock from the PHY";
            return false;
        }
    }
    for (int a = 0; a < 32 && phy < 0; a++) {
        const uint16_t id = mdio_read(a, 2);
        if (id && id != 0xffff) phy = a;
    }
    if (phy < 0) {
        trouble = "no PHY answers";
        return false;
    }
    mdio_write(phy, 0, 0x8000);                                     // its own reset, half a second at the most
    const uint32_t r = craft_ms();
    while ((mdio_read(phy, 0) & 0x8000) && craft_ms() - r < 500) {}
    mdio_write(phy, 4, 0x01e1);                                     // 10 and 100 Mbit/s, half and full duplex
    mdio_write(phy, 0, 0x1200);                                     // agree on one of them

    ETH->MAC1USTCR = H5_CORE_HZ / 1000000 - 1;
    const uint8_t *const m = nif.hwaddr;
    ETH->MACA0HR = (uint32_t)m[5] << 8 | m[4];
    ETH->MACA0LR = (uint32_t)m[3] << 24 | (uint32_t)m[2] << 16 | (uint32_t)m[1] << 8 | m[0];
    ETH->MACPFR = ETH_MACPFR_PM;                                    // its own, broadcasts and all multicasts (mDNS)
    ETH->DMASBMR |= ETH_DMASBMR_AAL | ETH_DMASBMR_FB;
    ETH->MTLTQOMR |= ETH_MTLTQOMR_TSF;
    ETH->MTLRQOMR |= ETH_MTLRQOMR_RSF;

    for (unsigned i = 0; i < RX_N; i++) rx_give(i);
    ETH->DMACTDLAR = (uint32_t)tx;
    ETH->DMACTDRLR = TX_N - 1;
    ETH->DMACTDTPR = (uint32_t)tx;
    ETH->DMACRDLAR = (uint32_t)rx;
    ETH->DMACRDRLR = RX_N - 1;
    ETH->DMACTCR = 32u << ETH_DMACTCR_TPBL_Pos | ETH_DMACTCR_ST;
    ETH->DMACRCR = 32u << ETH_DMACRCR_RPBL_Pos | FRAME << ETH_DMACRCR_RBSZ_Pos | ETH_DMACRCR_SR;
    ETH->MACCR = ETH_MACCR_CST | ETH_MACCR_ACS | ETH_MACCR_FES | ETH_MACCR_DM | ETH_MACCR_TE | ETH_MACCR_RE;
    ETH->DMACRDTPR = (uint32_t)&rx[RX_N];
    return true;
}

// ---- lwIP

u32_t sys_now(void) { return craft_ms(); }

static err_t netif_up(struct netif *n) {
    // An address of its own, from the chip's serial number: marked as made locally, not a maker's
    uint8_t uid[12];
    const size_t len = craft_platform_uid(uid, sizeof uid);
    uint32_t h = 2166136261u, g = 5381;
    for (size_t i = 0; i < len; i++) {
        h = (h ^ uid[i]) * 16777619u;
        g = g * 33 + uid[i];
    }
    const uint8_t mac[6] = { 0x02, (uint8_t)g, (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h };
    memcpy(n->hwaddr, mac, 6);
    n->hwaddr_len = 6;
    n->mtu = 1500;
    n->name[0] = 'e';
    n->name[1] = 'n';
    n->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET | NETIF_FLAG_IGMP;
    n->output = etharp_output;
    n->linkoutput = frame_out;
    return ERR_OK;
}

static void moves(void) {
    frames_in();
    sys_check_timeouts();
}

void eth_init(void) {
    lwip_init();
    netif_add_noaddr(&nif, NULL, netif_up, netif_input);
    netif_set_hostname(&nif, id_name());
    if (!mac_start()) return;
    netif_set_default(&nif);
    netif_set_up(&nif);
    netline_start(&nif, moves);
    dhcp_start(&nif);
}

void eth_poll(void) {
    if (trouble) return;
    link_poll();
    moves();
    netline_poll();
}

void eth_status(char *buf, size_t n) {
    if (trouble) snprintf(buf, n, "net: %s\n", trouble);
    else if (!netif_is_link_up(&nif)) snprintf(buf, n, "net: no cable\n");
    else if (ip4_addr_isany_val(*netif_ip4_addr(&nif))) snprintf(buf, n, "net: no address yet, %d Mbit/s\n", fast ? 100 : 10);
    else snprintf(buf, n, "net: up, %s port %d (%s.local), %d Mbit/s %s duplex%s\n", ip4addr_ntoa(netif_ip4_addr(&nif)),
                  NETLINE_PORT, id_name(), fast ? 100 : 10, full ? "full" : "half", netline_client() ? ", client connected" : "");
}

void eth_phy(char *buf, size_t n) {
    size_t at = (size_t)snprintf(buf, n, "phy %d:", phy);
    for (int i = 0; i < 32 && phy >= 0; i++) {
        if (i == 7 || (i > 7 && i < 17)) continue;
        at += (size_t)snprintf(buf + at, n - at, " %d=%04x", i, mdio_read(phy, i));
    }
    snprintf(buf + at, n - at, "\n");
}
