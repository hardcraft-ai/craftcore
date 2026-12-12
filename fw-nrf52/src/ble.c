// SPDX-License-Identifier: Apache-2.0
// Bluetooth LE on an nRF52840 through Nordic's SoftDevice (S140 7.x, which the bootloader keeps in flash): the same
// line service as every Hardcraft adapter, so the console and other tools find and use it alike.
//
//   service  B72B0001-CE61-48A9-8A39-81A476335192
//   command  …0002  write a line; every write ends one
//   response …0003  notifications with the replies
//   status   …0005  one readable line
//
// As on a Pico, the command takes only an encrypted link, and pairing is LE Secure Connections alone, "just works"
// (the device has no display or keypad): the key comes from P-256 Diffie-Hellman, so a listener cannot read the
// link. A peer that offers only legacy pairing is turned away. The SoftDevice runs the pairing and asks the program
// for the Diffie-Hellman key, worked out with micro-ecc. Bonds keep the keys in flash (bonds.c), so a peer that
// paired once encrypts again without pairing. Lines that come over the link are trusted like those over USB.
//
// The SoftDevice is enabled before USB starts; from then on it owns the radio, the clocks and the POWER
// peripheral, and passes the USB supply events on as SoC events.
#include <stdio.h>
#include <string.h>

#include "craft.h"
#include "craft_ble.h"
#include "id.h"
#include "line.h"
#include "nrf52.h"
#include "nrf_mbr.h"
#include "nrf_sdm.h"
#include "nrf_soc.h"
#include "ble.h"
#include "ble_gap.h"
#include "ble_gatts.h"
#include "bonds.h"
#include "uECC.h"

#define CONN_TAG 1
#define MTU 247

// B72Bxxxx-CE61-48A9-8A39-81A476335192, as the SoftDevice takes a 128-bit base: little endian, bytes 12-13 the 16-bit part
static const ble_uuid128_t BASE = { { 0x92, 0x51, 0x33, 0x76, 0xa4, 0x81, 0x39, 0x8a, 0xa9, 0x48, 0x61, 0xce, 0x00, 0x00, 0x2b, 0xb7 } };
static uint8_t uuid_type;
static ble_gatts_char_handles_t h_command, h_response, h_status;
static uint8_t adv_handle = BLE_GAP_ADV_SET_HANDLE_NOT_SET;
static uint8_t adv_buf[31], scan_buf[31];
static uint16_t con = BLE_CONN_HANDLE_INVALID, mtu = 23;
static bool notify_on, enabled, sd_on, secure;
static ble_gap_addr_t peer;                 // the connected peer, by its identity when the SoftDevice resolved it

// Pairing: the device's P-256 key pair (made at start), and what the pairing in progress brings
static uint8_t own_private[32];
static ble_gap_lesc_p256_pk_t own_pk, peer_pk;
static ble_gap_enc_key_t new_enc;
static ble_gap_id_key_t new_id;
static uint32_t ram_needed;
// A start with Bluetooth that hangs or faults would end in the watchdog's restart, over and over. GPREGRET2 keeps a
// mark over a reset from enabling the SoftDevice until the program runs: a start that finds it goes without
// Bluetooth and says so (++ble); ++rst tries again.
#define STARTING 0xb1
static bool skipped;

static uint8_t rx[1024];
static size_t rx_head, rx_tail;
static uint8_t tx[4096];
static size_t tx_head, tx_tail;
static craft_input_t ble_in;

static void rx_put(uint8_t c) {
    size_t next = (rx_head + 1) % sizeof rx;
    if (next != rx_tail) { rx[rx_head] = c; rx_head = next; }
}

static void send_some(void) {
    while (con != BLE_CONN_HANDLE_INVALID && notify_on && tx_tail != tx_head) {
        uint8_t chunk[MTU - 3];
        uint16_t max = mtu - 3, n = 0;
        size_t t = tx_tail;
        while (n < max && t != tx_head) { chunk[n++] = tx[t]; t = (t + 1) % sizeof tx; }
        ble_gatts_hvx_params_t p = { .handle = h_response.value_handle, .type = BLE_GATT_HVX_NOTIFICATION, .p_len = &n, .p_data = chunk };
        if (sd_ble_gatts_hvx(con, &p) != NRF_SUCCESS) return;     // the queue is full: again when one is sent
        tx_tail = t;
    }
}

static void ble_sink(const void *data, size_t n) {
    if (con == BLE_CONN_HANDLE_INVALID || !notify_on) return;
    const uint8_t *p = data;
    for (size_t i = 0; i < n; i++) {
        size_t next = (tx_head + 1) % sizeof tx;
        if (next == tx_tail) break;          // the client does not read fast enough: the rest is dropped
        tx[tx_head] = p[i];
        tx_head = next;
    }
    send_some();
}

static void advertise(void) {
    if (adv_handle == BLE_GAP_ADV_SET_HANDLE_NOT_SET) {
        // Flags, the device's short name (up to 8 characters) and the service; the whole name in the scan response
        const char *title = craft_device()->title, *full = id_ble_name();
        uint8_t n = 0, t = (uint8_t)strlen(title), f = (uint8_t)strlen(full);
        if (t > 8) t = 8;
        if (f > sizeof scan_buf - 2) f = sizeof scan_buf - 2;
        adv_buf[n++] = 2; adv_buf[n++] = BLE_GAP_AD_TYPE_FLAGS; adv_buf[n++] = BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE;
        adv_buf[n++] = t + 1; adv_buf[n++] = BLE_GAP_AD_TYPE_SHORT_LOCAL_NAME;
        memcpy(adv_buf + n, title, t); n += t;
        adv_buf[n++] = 17; adv_buf[n++] = BLE_GAP_AD_TYPE_128BIT_SERVICE_UUID_COMPLETE;
        memcpy(adv_buf + n, BASE.uuid128, 16); adv_buf[n + 12] = 0x01; n += 16;
        scan_buf[0] = f + 1; scan_buf[1] = BLE_GAP_AD_TYPE_COMPLETE_LOCAL_NAME;
        memcpy(scan_buf + 2, full, f);
        ble_gap_adv_data_t data = { .adv_data = { adv_buf, n }, .scan_rsp_data = { scan_buf, (uint16_t)(f + 2) } };
        ble_gap_adv_params_t p = {
            .properties = { .type = BLE_GAP_ADV_TYPE_CONNECTABLE_SCANNABLE_UNDIRECTED },
            .interval = 160,                     // 100 ms
            .duration = 0, .filter_policy = BLE_GAP_ADV_FP_ANY, .primary_phy = BLE_GAP_PHY_1MBPS,
        };
        sd_ble_gap_adv_set_configure(&adv_handle, &data, &p);
    }
    sd_ble_gap_adv_start(adv_handle, CONN_TAG);
}

static void status_set(void) {
    const char *s = craft_device()->what;
    ble_gatts_value_t v = { .len = (uint16_t)strlen(s), .offset = 0, .p_value = (uint8_t *)s };
    sd_ble_gatts_value_set(BLE_CONN_HANDLE_INVALID, h_status.value_handle, &v);
}

static void add_char(uint16_t service, uint16_t uuid16, ble_gatt_char_props_t props, uint16_t max, bool encrypted,
                     ble_gatts_char_handles_t *h) {
    ble_uuid_t uuid = { .uuid = uuid16, .type = uuid_type };
    ble_gatts_attr_md_t md = { .vloc = BLE_GATTS_VLOC_STACK, .vlen = 1 }, cccd = { .vloc = BLE_GATTS_VLOC_STACK };
    BLE_GAP_CONN_SEC_MODE_SET_OPEN(&md.read_perm);
    if (encrypted) BLE_GAP_CONN_SEC_MODE_SET_ENC_NO_MITM(&md.write_perm);   // a write on a plain link asks for pairing
    else BLE_GAP_CONN_SEC_MODE_SET_OPEN(&md.write_perm);
    BLE_GAP_CONN_SEC_MODE_SET_OPEN(&cccd.read_perm);
    BLE_GAP_CONN_SEC_MODE_SET_OPEN(&cccd.write_perm);
    ble_gatts_char_md_t cmd = { .char_props = props, .p_cccd_md = props.notify ? &cccd : NULL };
    ble_gatts_attr_t value = { .p_uuid = &uuid, .p_attr_md = &md, .init_len = 0, .max_len = max };
    sd_ble_gatts_characteristic_add(service, &cmd, &value, h);
}

// micro-ecc's random numbers, from the SoftDevice's pool (it owns the RNG); the pool refills as the chip runs
static int rng(uint8_t *dest, unsigned size) {
    while (size) {
        uint8_t have = 0;
        sd_rand_application_bytes_available_get(&have);
        if (!have) continue;
        uint8_t n = have < size ? have : (uint8_t)size;
        if (sd_rand_application_vector_get(dest, n) != NRF_SUCCESS) continue;
        dest += n;
        size -= n;
    }
    return 1;
}

// SMP sends the key's X and Y little endian, micro-ecc wants them big endian: each 32-byte half reversed
static void swap_halves(uint8_t *dst, const uint8_t *src, int halves) {
    for (int h = 0; h < halves; h++)
        for (int i = 0; i < 32; i++) dst[h * 32 + i] = src[h * 32 + 31 - i];
}

static void make_key(void) {
    uint8_t pub[64];
    uECC_set_rng(rng);
    uECC_make_key(pub, own_private, uECC_secp256r1());
    swap_halves(own_pk.pk, pub, 2);
}

static void dhkey_reply(uint16_t h) {
    uint8_t pub[64], secret[32];
    ble_gap_lesc_dhkey_t dh;
    swap_halves(pub, peer_pk.pk, 2);
    // A point off the curve would leak the private key: answer with noise, so that the pairing's check fails
    if (uECC_valid_public_key(pub, uECC_secp256r1()) && uECC_shared_secret(pub, own_private, secret, uECC_secp256r1()))
        swap_halves(dh.key, secret, 1);
    else rng(dh.key, sizeof dh.key);
    sd_ble_gap_lesc_dhkey_reply(h, &dh);
}

static void identities_set(void) {
    const ble_gap_id_key_t *ids[BONDS_MAX];
    int n = bonds_identities(ids);
    sd_ble_gap_device_identities_set(n ? ids : NULL, NULL, (uint8_t)n);
}

static void fault(uint32_t id, uint32_t pc, uint32_t info) {
    (void)id; (void)pc; (void)info;
    NVIC_SystemReset();
}

bool ble_init(void) {
    ble_in.sink = ble_sink;
    ble_in.trusted = true;                  // only an encrypted link writes the command: see above
    // Interrupts, and the SVC calls into the MBR and the SoftDevice, go through the MBR's vector table from here on:
    // the MBR passes them to the SoftDevice, which handles its own and passes the program's on to the vector table
    // the bootloader told it of. (The SoftDevice was set up by the bootloader: running its reset again, with the
    // MBR's INIT_SD, would stop it passing interrupts on.) The calls into the SoftDevice that USB makes need this
    // too, with Bluetooth or without.
    SCB->VTOR = 0;
    __DSB();
    skipped = NRF_POWER->GPREGRET2 == STARTING;
    if (skipped) { NRF_POWER->GPREGRET2 = 0; return false; }
    NRF_POWER->GPREGRET2 = STARTING;
    // The 32 kHz clock from the chip's RC oscillator, calibrated as Nordic advises: no crystal is needed
    nrf_clock_lf_cfg_t lf = { .source = NRF_CLOCK_LF_SRC_RC, .rc_ctiv = 16, .rc_temp_ctiv = 2, .accuracy = NRF_CLOCK_LF_ACCURACY_500_PPM };
    if (sd_softdevice_enable(&lf, fault) != NRF_SUCCESS) return false;
    sd_on = true;

    uint32_t ram = CRAFT_RAM;
    ble_cfg_t c;
    memset(&c, 0, sizeof c);
    c.gap_cfg.role_count_cfg = (ble_gap_cfg_role_count_t){ .adv_set_count = 1, .periph_role_count = 1 };
    sd_ble_cfg_set(BLE_GAP_CFG_ROLE_COUNT, &c, ram);
    memset(&c, 0, sizeof c);
    c.conn_cfg.conn_cfg_tag = CONN_TAG;
    c.conn_cfg.params.gap_conn_cfg = (ble_gap_conn_cfg_t){ .conn_count = 1, .event_length = BLE_GAP_EVENT_LENGTH_DEFAULT };
    sd_ble_cfg_set(BLE_CONN_CFG_GAP, &c, ram);
    memset(&c, 0, sizeof c);
    c.conn_cfg.conn_cfg_tag = CONN_TAG;
    c.conn_cfg.params.gatt_conn_cfg.att_mtu = MTU;
    sd_ble_cfg_set(BLE_CONN_CFG_GATT, &c, ram);
    memset(&c, 0, sizeof c);
    c.conn_cfg.conn_cfg_tag = CONN_TAG;
    c.conn_cfg.params.gatts_conn_cfg.hvn_tx_queue_size = 4;
    sd_ble_cfg_set(BLE_CONN_CFG_GATTS, &c, ram);
    memset(&c, 0, sizeof c);
    c.common_cfg.vs_uuid_cfg.vs_uuid_count = 1;
    sd_ble_cfg_set(BLE_COMMON_CFG_VS_UUID, &c, ram);
    uint32_t base = ram;
    if (sd_ble_enable(&base) != NRF_SUCCESS) {
        ram_needed = base;                  // the link script gives the SoftDevice too little RAM
        sd_softdevice_disable();
        sd_on = false;
        return false;
    }
    enabled = true;

    ble_gap_conn_sec_mode_t open;
    BLE_GAP_CONN_SEC_MODE_SET_OPEN(&open);
    const char *name = id_ble_name();
    sd_ble_gap_device_name_set(&open, (const uint8_t *)name, (uint16_t)strlen(name));
    ble_gap_conn_params_t cp = { .min_conn_interval = 6, .max_conn_interval = 24, .slave_latency = 0, .conn_sup_timeout = 400 };
    sd_ble_gap_ppcp_set(&cp);

    sd_ble_uuid_vs_add(&BASE, &uuid_type);
    ble_uuid_t su = { .uuid = 0x0001, .type = uuid_type };
    uint16_t service;
    sd_ble_gatts_service_add(BLE_GATTS_SRVC_TYPE_PRIMARY, &su, &service);
    add_char(service, 0x0002, (ble_gatt_char_props_t){ .write = 1, .write_wo_resp = 1 }, MTU - 3, true, &h_command);
    add_char(service, 0x0003, (ble_gatt_char_props_t){ .notify = 1 }, MTU - 3, false, &h_response);
    add_char(service, 0x0005, (ble_gatt_char_props_t){ .read = 1 }, 64, false, &h_status);
    status_set();
    make_key();
    bonds_load();
    identities_set();
    advertise();
    return true;
}

bool ble_enabled(void) { return enabled; }

void ble_started(void) {
    if (sd_on) sd_power_gpregret_clr(1, 0xff);
    else if (!skipped) NRF_POWER->GPREGRET2 = 0;
}

void ble_status(char *out, size_t n) {
    if (skipped)
        snprintf(out, n, "bluetooth off: the last start with it did not get going, so this one went without (++rst tries again)\n");
    else if (!enabled && ram_needed)
        snprintf(out, n, "bluetooth off: the SoftDevice wants the program's RAM to start at 0x%08lx\n", (unsigned long)ram_needed);
    else if (!enabled)
        snprintf(out, n, "bluetooth off: the SoftDevice did not start\n");
    else if (con == BLE_CONN_HANDLE_INVALID)
        snprintf(out, n, "bluetooth: advertising as %s, %d paired\n", id_ble_name(), bonds_count());
    else
        snprintf(out, n, "bluetooth: connected as %s, %s, MTU %u%s\n", id_ble_name(),
                 secure ? "encrypted (LE Secure Connections)" : "not encrypted yet", mtu, notify_on ? "" : ", no notifications asked");
}
uint32_t ble_ram_needed(void) { return ram_needed; }

void ble_forget(void) {
    if (!enabled) return;
    bonds_forget();
    if (con == BLE_CONN_HANDLE_INVALID) identities_set();
}

static void on_ble(const ble_evt_t *e) {
    switch (e->header.evt_id) {
    case BLE_GAP_EVT_CONNECTED:
        con = e->evt.gap_evt.conn_handle;
        peer = e->evt.gap_evt.params.connected.peer_addr;
        mtu = 23;
        secure = false;
        break;
    case BLE_GAP_EVT_DISCONNECTED:
        con = BLE_CONN_HANDLE_INVALID;
        notify_on = secure = false;
        identities_set();                   // a new bond's peer is known by its private address from now on
        tx_head = tx_tail = 0;
        ble_in.len = 0;
        ble_in.escape = false;
        advertise();
        break;
    case BLE_GAP_EVT_PHY_UPDATE_REQUEST: {
        ble_gap_phys_t phys = { .tx_phys = BLE_GAP_PHY_AUTO, .rx_phys = BLE_GAP_PHY_AUTO };
        sd_ble_gap_phy_update(e->evt.gap_evt.conn_handle, &phys);
        break;
    }
    case BLE_GAP_EVT_DATA_LENGTH_UPDATE_REQUEST:
        sd_ble_gap_data_length_update(e->evt.gap_evt.conn_handle, NULL, NULL);
        break;
    case BLE_GAP_EVT_SEC_PARAMS_REQUEST: {
        uint16_t h = e->evt.gap_evt.conn_handle;
        if (!e->evt.gap_evt.params.sec_params_request.peer_params.lesc) {
            sd_ble_gap_sec_params_reply(h, BLE_GAP_SEC_STATUS_AUTH_REQ, NULL, NULL);     // legacy pairing only
            break;
        }
        ble_gap_sec_params_t own = {
            .bond = 1, .mitm = 0, .lesc = 1, .keypress = 0, .io_caps = BLE_GAP_IO_CAPS_NONE, .oob = 0,
            .min_key_size = 16, .max_key_size = 16, .kdist_own = { 0 }, .kdist_peer = { .id = 1 },
        };
        memset(&new_enc, 0, sizeof new_enc);
        memset(&new_id, 0, sizeof new_id);
        ble_gap_sec_keyset_t keys = {
            .keys_own = { .p_enc_key = &new_enc, .p_pk = &own_pk },     // the long-term key, worked out here
            .keys_peer = { .p_id_key = &new_id, .p_pk = &peer_pk },     // the peer's identity and public key
        };
        sd_ble_gap_sec_params_reply(h, BLE_GAP_SEC_STATUS_SUCCESS, &own, &keys);
        break;
    }
    case BLE_GAP_EVT_LESC_DHKEY_REQUEST:
        dhkey_reply(e->evt.gap_evt.conn_handle);
        break;
    case BLE_GAP_EVT_AUTH_STATUS: {
        const ble_gap_evt_auth_status_t *a = &e->evt.gap_evt.params.auth_status;
        if (a->auth_status != BLE_GAP_SEC_STATUS_SUCCESS || !a->lesc || !a->bonded) break;
        bond_t b = { .id = new_id, .enc = new_enc };
        if (!a->kdist_peer.id) b.id.id_addr_info = peer;    // a peer with a fixed address gives no identity
        bonds_add(&b);
        break;
    }
    case BLE_GAP_EVT_SEC_INFO_REQUEST: {
        // A bonded peer encrypts with the key it keeps: give the same one, or none so that it pairs again
        const bond_t *b = bonds_find(&e->evt.gap_evt.params.sec_info_request.peer_addr);
        sd_ble_gap_sec_info_reply(e->evt.gap_evt.conn_handle, b ? &b->enc.enc_info : NULL, NULL, NULL);
        break;
    }
    case BLE_GAP_EVT_CONN_SEC_UPDATE: {
        // Encrypted, by a key from LE Secure Connections: every key this device pairs or keeps is one
        const ble_gap_conn_sec_t *c = &e->evt.gap_evt.params.conn_sec_update.conn_sec;
        secure = c->sec_mode.sm == 1 && c->sec_mode.lv >= 2;
        break;
    }
    case BLE_GATTS_EVT_SYS_ATTR_MISSING:
        sd_ble_gatts_sys_attr_set(e->evt.gatts_evt.conn_handle, NULL, 0, 0);
        break;
    case BLE_GATTS_EVT_EXCHANGE_MTU_REQUEST: {
        uint16_t want = e->evt.gatts_evt.params.exchange_mtu_request.client_rx_mtu;
        sd_ble_gatts_exchange_mtu_reply(e->evt.gatts_evt.conn_handle, MTU);
        mtu = want < MTU ? (want < 23 ? 23 : want) : MTU;
        break;
    }
    case BLE_GATTS_EVT_WRITE: {
        const ble_gatts_evt_write_t *w = &e->evt.gatts_evt.params.write;
        if (w->handle == h_response.cccd_handle && w->len >= 2) {
            notify_on = w->data[0] & 1;
            send_some();
        } else if (w->handle == h_command.value_handle && secure) {
            for (uint16_t i = 0; i < w->len; i++) rx_put(w->data[i]);
            // BLE terminal apps send no newline: every write ends a line
            if (w->len && w->data[w->len - 1] != '\n' && w->data[w->len - 1] != '\r') rx_put('\n');
        }
        break;
    }
    case BLE_GATTS_EVT_HVN_TX_COMPLETE:
        send_some();
        break;
    case BLE_GATTS_EVT_TIMEOUT:
        sd_ble_gap_disconnect(e->evt.gatts_evt.conn_handle, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
        break;
    default:
        break;
    }
}

void ble_poll(void) {
    if (!enabled) return;
    static uint32_t buf[(BLE_EVT_LEN_MAX(MTU) + 3) / 4];
    for (;;) {
        uint16_t len = sizeof buf;
        if (sd_ble_evt_get((uint8_t *)buf, &len) != NRF_SUCCESS) break;
        on_ble((const ble_evt_t *)buf);
    }
    for (uint32_t id; sd_evt_get(&id) == NRF_SUCCESS;) {
        usb_soc_event(id);
        bonds_flash_event(id);
    }
    bonds_poll();
    while (rx_tail != rx_head) {
        uint8_t ch = rx[rx_tail];
        rx_tail = (rx_tail + 1) % sizeof rx;
        craft_feed(&ble_in, ch);
    }
}
