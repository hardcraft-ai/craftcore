// SPDX-License-Identifier: Apache-2.0
// The line protocol on Bluetooth LE, through ESP-IDF's NimBLE: the same service as on a Pico W (fw-pico/src/craft_gatt.gatt).
// What is written waits in a buffer for the main task, and what it answers in another until the stack takes it.
#include "radio.h"

#include <string.h>

#include "craft.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "id.h"
#include "line.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

void ble_store_config_init(void);       // NimBLE's bonds in NVS; its header does not declare it

// B72B000n-CE61-48A9-8A39-81A476335192: 1 the service, 2 command, 3 response, 5 status
#define CRAFT_UUID(n) BLE_UUID128_INIT(0x92, 0x51, 0x33, 0x76, 0xa4, 0x81, 0x39, 0x8a, 0xa9, 0x48, 0x61, 0xce, n, 0x00, 0x2b, 0xb7)
static const ble_uuid128_t SERVICE = CRAFT_UUID(1), COMMAND = CRAFT_UUID(2), RESPONSE = CRAFT_UUID(3), STATUS = CRAFT_UUID(5);

static StreamBufferHandle_t rx, tx;
static volatile uint16_t con = BLE_HS_CONN_HANDLE_NONE;
static volatile bool notify_on, fresh;
static uint16_t h_response;
static uint8_t own_addr;

static int access_cb(uint16_t c, uint16_t attr, struct ble_gatt_access_ctxt *x, void *arg) {
    (void)c; (void)attr; (void)arg;
    if (x->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint8_t last = 0;
        for (struct os_mbuf *m = x->om; m; m = SLIST_NEXT(m, om_next)) {
            if (!m->om_len) continue;
            xStreamBufferSend(rx, m->om_data, m->om_len, 0);
            last = m->om_data[m->om_len - 1];
        }
        // BLE terminal apps do not send a newline: every write ends a line
        if (last && last != '\n' && last != '\r') xStreamBufferSend(rx, "\n", 1, 0);
        return 0;
    }
    char s[160];
    net_status(s, sizeof s);
    return os_mbuf_append(x->om, s, (uint16_t)strlen(s)) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
}

static const struct ble_gatt_svc_def SERVICES[] = {
    { .type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &SERVICE.u, .characteristics = (struct ble_gatt_chr_def[]) {
        { .uuid = &COMMAND.u, .access_cb = access_cb,
          .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC },
        { .uuid = &RESPONSE.u, .access_cb = access_cb, .val_handle = &h_response, .flags = BLE_GATT_CHR_F_NOTIFY },
        { .uuid = &STATUS.u, .access_cb = access_cb, .flags = BLE_GATT_CHR_F_READ },
        { 0 } } },
    { 0 }
};

static void advertise(void);

static int on_gap(struct ble_gap_event *e, void *arg) {
    struct ble_gap_conn_desc d;
    (void)arg;
    switch (e->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (e->connect.status == 0) { fresh = true; con = e->connect.conn_handle; } else advertise();
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        con = BLE_HS_CONN_HANDLE_NONE;
        notify_on = false;
        advertise();
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (e->subscribe.attr_handle == h_response) notify_on = e->subscribe.cur_notify;
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING:          // the other side has forgotten us: so do we, and pair again
        if (ble_gap_conn_find(e->repeat_pairing.conn_handle, &d) == 0) ble_store_util_delete_peer(&d.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;
    default:
        break;
    }
    return 0;
}

static void advertise(void) {
    // Flags, the device's short name and the service; the complete name goes in the scan response
    struct ble_hs_adv_fields f = { .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP };
    const char *title = craft_device()->title, *full = id_ble_name();
    f.name = (const uint8_t *)title;
    f.name_len = (uint8_t)strnlen(title, 8);
    f.uuids128 = &SERVICE;
    f.num_uuids128 = 1;
    f.uuids128_is_complete = 1;
    ble_gap_adv_set_fields(&f);
    struct ble_hs_adv_fields r = { .name = (const uint8_t *)full, .name_len = (uint8_t)strnlen(full, 29), .name_is_complete = 1 };
    ble_gap_adv_rsp_set_fields(&r);
    struct ble_gap_adv_params p = { .conn_mode = BLE_GAP_CONN_MODE_UND, .disc_mode = BLE_GAP_DISC_MODE_GEN, .itvl_min = 0x30, .itvl_max = 0x30 };
    ble_gap_adv_start(own_addr, NULL, BLE_HS_FOREVER, &p, on_gap, NULL);
}

static void on_sync(void) {
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &own_addr);
    advertise();
}

static void host(void *arg) { (void)arg; nimble_port_run(); nimble_port_freertos_deinit(); }

static void ble_sink(const void *data, size_t n) {      // a client that does not read loses the rest
    if (con != BLE_HS_CONN_HANDLE_NONE && notify_on) xStreamBufferSend(tx, data, n, pdMS_TO_TICKS(50));
}

void ble_init(void) {
    rx = xStreamBufferCreate(1024, 1);
    tx = xStreamBufferCreate(4096, 1);
    if (!rx || !tx || nimble_port_init() != ESP_OK) return;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    // LE Secure Connections, "just works": no display or keypad on the board. The link is encrypted, so that a listener
    // cannot read the Wi-Fi password, and the bond is kept
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_gatts_count_cfg(SERVICES);
    ble_gatts_add_svcs(SERVICES);
    ble_svc_gap_device_name_set(id_ble_name());
    ble_store_config_init();
    nimble_port_freertos_init(host);
}

void ble_poll(void) {
    static craft_input_t in = { .sink = ble_sink, .trusted = true };    // COMMAND wants an encrypted link
    static uint8_t chunk[244];
    static size_t held;                                 // of chunk, not yet taken by the stack
    uint8_t b[64];
    if (!rx || !tx) return;
    if (fresh) {                                        // a new client: nothing of the last one's
        fresh = false;
        xStreamBufferReset(tx);
        held = 0;
        in.len = 0;
        in.escape = false;
    }
    for (size_t n; (n = xStreamBufferReceive(rx, b, sizeof b, 0)) != 0; )
        for (size_t i = 0; i < n; i++) craft_feed(&in, b[i]);
    const uint16_t c = con;
    if (c == BLE_HS_CONN_HANDLE_NONE || !notify_on) { held = 0; return; }
    for (int i = 0; i < 8; i++) {
        size_t max = ble_att_mtu(c);
        max = max < 23 ? 20 : max - 3 > sizeof chunk ? sizeof chunk : max - 3;
        if (!held) held = xStreamBufferReceive(tx, chunk, max, 0);
        if (!held) return;
        struct os_mbuf *m = ble_hs_mbuf_from_flat(chunk, (uint16_t)held);
        if (!m || ble_gatts_notify_custom(c, h_response, m) != 0) return;      // full: the same piece at the next turn
        held = 0;
    }
}
