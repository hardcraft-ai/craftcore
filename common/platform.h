// SPDX-License-Identifier: Apache-2.0
// What the shared part of craftcore (common/) asks of a platform (fw-pico/, fw-stm32/). The platform also gives
// craft_init(), craft_poll(), craft_led() and craft_led_state() of craft.h, and feeds its links to craft_feed().
//
// CRAFT_FW names the platform in ++ver, ++id and ++fw ("fw-pico", "fw-stm32"); CRAFT_VERSION and CRAFT_TARGET (the
// board) come from the build.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The chip's unique id, as bytes: the serial number is their hex digits, the name's six digits a hash of them
size_t craft_platform_uid(uint8_t *out, size_t max);
// Restarts the chip (++rst)
void craft_platform_reboot(void);
// A command of the platform's own (++wifi on a board with a radio, ++dfu on an STM32), without its "++": true if it
// was one. Called before the device's own commands.
bool craft_platform_command(const char *line, bool trusted);
// Those commands for ++help, between craftcore's and the device's: "++wifi [ssid password | off]  "
extern const char craft_platform_help[];
// ++fw: the firmware update or what stands for it on this platform
void fw_command(const char *args, bool trusted, void (*reply)(const char *));
