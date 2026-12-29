// SPDX-License-Identifier: Apache-2.0
// Flash layout and update state shared by the bootloader and the application: the same on an RP2040 with 2 MB of
// flash and an RP2350 with 4 MB (the Pico 2's upper 2 MB hold only what the SDK keeps at the end of flash).
//
//   0x000000  bootloader (32 kB, with the second stage boot code in its first 256 bytes)
//   0x008000  slot A: the application that runs; its last sector is the manifest
//   0x0F7000  slot B: staging, same size; a new image is received here, and after an update it holds the previous one
//   0x1E6000  journal: update request, progress of the swap, trial and confirmation
//   0x1E7000  scratch: eight sectors used in turn while two sectors change places
//   0x1F0000  settings: never touched by an update (Wi-Fi settings, Bluetooth bonds)
#pragma once
#include <stdint.h>

#define SECTOR            0x1000u
#define BOOT_SIZE         0x8000u
#define SLOT_SIZE         0xEF000u
#define SLOT_A            BOOT_SIZE
#define SLOT_B            (SLOT_A + SLOT_SIZE)
#define JOURNAL           (SLOT_B + SLOT_SIZE)
#define SCRATCH           (JOURNAL + SECTOR)
#define SCRATCH_SECTORS   8u
#define SETTINGS          0x1F0000u
// Within the settings, on a board with 2 MB: modules from their start, then the log of events (two sectors, common/log.h),
// the Wi-Fi settings (0xD000) and the Bluetooth bonds (0xE000)
#define LOG_AT_IN_SETTINGS 0xB000u
#define MANIFEST_OFFSET   (SLOT_SIZE - SECTOR)       // within a slot
#define IMAGE_MAX         MANIFEST_OFFSET
#define BOOT_VERSION_AT   (BOOT_SIZE - 16u)          // 16 characters, zero padded

// What a slot holds. Written by the build for the first image and by the application for a received one.
typedef struct {
    uint32_t magic;
    uint32_t size;              // bytes of image at the start of the slot
    uint8_t sha256[32];         // of those bytes
    char version[24];
    char target[16];            // board the image was built for, e.g. "pico_w"
    uint32_t crc;               // CRC-32 of the fields above
} manifest_t;
#define MANIFEST_MAGIC    0x464d4342u                // "BCMF"

// Journal sector. Flash bits only go from 1 to 0 without an erase, so progress is recorded by clearing one byte at a
// time. The bootloader never erases the journal; the application erases it when it starts receiving a new image.
#define J_HEADER          0u                         // page 0: journal_header_t, written when a swap starts
#define J_FLAGS           256u                       // page 1: one byte per flag below, 0xFF = not set
#define J_STEPS_SWAP      512u                       // three bytes per sector pair
#define J_STEPS_REVERT    2048u
enum {
    F_REQUEST,          // application: install the image in slot B
    F_SWAP_START,       // bootloader: the slots are changing places
    F_SWAP_DONE,
    F_TRIAL,            // bootloader: the new image has been started once
    F_CONFIRM,          // application: the new image works, keep it
    F_REVERT_START,     // bootloader: no confirmation before the next start, changing back
    F_REVERT_DONE,
    F_REJECTED,         // bootloader: the image in slot B did not match its manifest
};
typedef struct {
    uint32_t magic;
    uint32_t pairs;             // sector pairs to exchange, the manifest sector last
    uint32_t crc;
} journal_header_t;
#define JOURNAL_MAGIC     0x4e4a4342u                // "BCJN"

// Fault injection for the update tests (bootloader built with BOOT_TEST): the application leaves a number in the
// watchdog scratch registers, and the bootloader restarts itself at that point of the swap, once.
#define TEST_MAGIC        0xfa11b007u
