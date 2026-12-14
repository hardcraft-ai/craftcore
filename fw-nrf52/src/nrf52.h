// SPDX-License-Identifier: Apache-2.0
// What the nRF52 part of craftcore shares between its files
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "nrf.h"
#ifdef NRF5340_XXAA_APPLICATION
#include "nrfx_config.h"                // the plain peripheral names (NRF_CLOCK, NRF_P0 ...) for the secure ones
#define CRAFT_WDT NRF_WDT0
#define CRAFT_DEVICEID NRF_FICR->INFO.DEVICEID
#else
#define CRAFT_WDT NRF_WDT
#define CRAFT_DEVICEID NRF_FICR->DEVICEID
#endif

// GPREGRET values the Adafruit nRF52 bootloader reads at its start
#define BOOT_UF2  0x57                  // stay in the bootloader, with its drive and serial port
#define BOOT_SKIP 0x6d                  // straight to the program

// The UART of a board without USB (uart.c): the line protocol on UART0, pins CRAFT_UART_TX and CRAFT_UART_RX of P0
void uart_init(void);
void uart_write(const void *data, uint32_t n);
int uart_read(uint8_t *buf, uint32_t max);
void uart_flush(void);

// The USB serial port (usb.c)
void usb_init(void);
void usb_poll(void);
void usb_write(const void *data, uint32_t n);
int usb_read(uint8_t *buf, uint32_t max);
void usb_disconnect(void);
// Set when the host opened the port at 1200 baud and closed it: the touch that asks for the bootloader
extern volatile bool usb_touch_1200;
// The USB supply events, as the SoftDevice passes them on once it is enabled (ble.c)
void usb_soc_event(uint32_t id);
