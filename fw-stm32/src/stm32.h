// SPDX-License-Identifier: Apache-2.0
// What the STM32 part of craftcore shares between its files
#pragma once
#include <stdint.h>

#include "stm32f0xx.h"

#define CRAFT_DFU_MAGIC 0xdf0d1f00u     // in craft_dfu_request: start the ROM's DFU bootloader at the next start
extern volatile uint32_t craft_dfu_request;

// The USB serial port (usb.c)
void usb_init(void);
void usb_poll(void);
void usb_write(const void *data, uint32_t n);
int usb_read(uint8_t *buf, uint32_t max);
void usb_disconnect(void);
