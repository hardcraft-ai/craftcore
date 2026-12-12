// SPDX-License-Identifier: Apache-2.0
// The Bluetooth bonds of an nRF52840 device (bonds.c): the keys of the peers it has paired with, kept in a flash page
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "ble_gap.h"

#define BONDS_MAX 8

typedef struct {
    ble_gap_id_key_t id;        // the peer's identity address, and its IRK when it gave one
    ble_gap_enc_key_t enc;      // the link's long-term key (LE Secure Connections)
} bond_t;

void bonds_load(void);
int bonds_count(void);
const bond_t *bonds_find(const ble_gap_addr_t *peer);
void bonds_add(const bond_t *b);        // replaces an older bond of the same peer; the oldest goes when all are taken
void bonds_forget(void);
// The peers' identities for the SoftDevice, which resolves their private addresses with them; the number given
int bonds_identities(const ble_gap_id_key_t **out);
void bonds_poll(void);                  // writes the page when it has changed, one SoftDevice flash step at a time
void bonds_flash_event(uint32_t id);    // the SoftDevice's NRF_EVT_FLASH_OPERATION_* events
bool bonds_saving(void);
