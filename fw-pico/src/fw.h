// SPDX-License-Identifier: Apache-2.0
// Firmware update: an image is received into the staging slot over the line protocol, checked, and handed to the
// bootloader, which exchanges it with the running image. The new image runs on trial until it is confirmed.
#pragma once
#include <stdbool.h>

// "++fw ..." (args without the "fw"). Replies through `reply`. Receiving and installing need a trusted stream.
void fw_command(const char *args, bool trusted, void (*reply)(const char *));
// From the main loop: restarts when asked, and when a trial has run out without confirmation.
void fw_poll(void);
