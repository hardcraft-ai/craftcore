// SPDX-License-Identifier: Apache-2.0
// Bluetooth LE on the STM32WBA through ST's host stack and link layer (ble_glue.c below it): the same line service
// as every Hardcraft adapter, so the console and other tools find and use it alike.
//
//   service  B72B0001-CE61-48A9-8A39-81A476335192
//   command  …0002  write a line; every write ends one
//   response …0003  notifications with the replies
//   status   …0005  one readable line
//
// As on the other boards, the command takes only an encrypted link, and pairing is LE Secure Connections alone,
// "just works" (the board has no display or keypad): the key comes from P-256 Diffie-Hellman, worked out on the
// chip's PKA, so a listener cannot read the link. A peer that offers only legacy pairing is turned away. The stack
// keeps the bonds, and ble_glue.c keeps them in the flash's last page, so a peer that paired once encrypts again
// without pairing. Lines that come over the link are trusted like those over the debug probe's serial port.
#include <stdio.h>
#include <string.h>

#include "craft_ble.h"
#include "ble_glue.h"
#include "craft.h"
#include "id.h"
#include "line.h"
#include "stm32wba.h"
#include "blestack.h"
#include "ble_core.h"

#define MTU 247                                                     // as the other boards: 244 bytes a notification
#define CHUNK (MTU - 3)
#define NO_LINK 0xffffu

// B72Bxxxx-CE61-48A9-8A39-81A476335192, little endian as the stack takes it: bytes 12-13 the 16-bit part
static const uint8_t BASE[16] = { 0x92, 0x51, 0x33, 0x76, 0xa4, 0x81, 0x39, 0x8a, 0xa9, 0x48, 0x61, 0xce,
                                  0x00, 0x00, 0x2b, 0xb7 };

static uint8_t started = 0xfe;          // BleStack_Init()'s status, 0 when Bluetooth runs; 0xfe before the start
static const char *failed;              // the first call of the set-up that the stack refused
static uint8_t failed_status;
static uint16_t service, h_command, h_response, h_status;
static uint16_t con = NO_LINK, mtu = 23;
static bool notify_on, secure, tx_blocked;

static uint8_t rx[1024];
static size_t rx_head, rx_tail;
static uint8_t tx[4096];
static size_t tx_head, tx_tail;
static craft_input_t ble_in;

static bool ok(const char *what, tBleStatus status) {
    if (status != BLE_STATUS_SUCCESS && !failed) { failed = what; failed_status = status; }
    return status == BLE_STATUS_SUCCESS;
}

static void rx_put(uint8_t c) {
    size_t next = (rx_head + 1) % sizeof rx;
    if (next != rx_tail) { rx[rx_head] = c; rx_head = next; }
}

static void send_some(void) {
    while (con != NO_LINK && notify_on && !tx_blocked && tx_tail != tx_head) {
        uint8_t chunk[CHUNK];
        uint16_t max = mtu - 3 < CHUNK ? mtu - 3 : CHUNK, n = 0;
        size_t t = tx_tail;
        while (n < max && t != tx_head) { chunk[n++] = tx[t]; t = (t + 1) % sizeof tx; }
        const tBleStatus s = aci_gatt_update_char_value(service, h_response, 0, (uint8_t)n, chunk);
        if (s == BLE_STATUS_INSUFFICIENT_RESOURCES) { tx_blocked = true; return; }   // again when the pool frees
        tx_tail = t;                    // sent, or refused for good: either way not again
    }
}

static void ble_sink(const void *data, size_t n) {
    if (con == NO_LINK || !notify_on) return;
    const uint8_t *p = data;
    for (size_t i = 0; i < n; i++) {
        size_t next = (tx_head + 1) % sizeof tx;
        if (next == tx_tail) break;     // the client does not read fast enough: the rest is dropped
        tx[tx_head] = p[i];
        tx_head = next;
    }
    send_some();
}

static void advertise(void) {
    // The whole name in the scan response; flags, the short name (up to 8 characters) and the service in the
    // advertisement: 3 + 10 + 18 bytes, the 31 there are
    const char *title = craft_device()->title, *full = id_ble_name();
    uint8_t t = (uint8_t)strlen(title), f = (uint8_t)strlen(full), scan[31], name[1 + 8], uuid[18];
    if (t > 8) t = 8;
    if (f > sizeof scan - 2) f = sizeof scan - 2;
    scan[0] = f + 1;
    scan[1] = AD_TYPE_COMPLETE_LOCAL_NAME;
    memcpy(scan + 2, full, f);
    ok("the scan response", hci_le_set_scan_response_data(f + 2, scan));
    name[0] = AD_TYPE_SHORTENED_LOCAL_NAME;
    memcpy(name + 1, title, t);
    // 100 ms; the flags (general discoverable, LE only) come with it
    if (!ok("advertising", aci_gap_set_discoverable(ADV_IND, 160, 160, GAP_PUBLIC_ADDR, 0, t + 1, name, 0, NULL, 0, 0)))
        return;
    uuid[0] = 17;
    uuid[1] = AD_TYPE_128_BIT_SERV_UUID_CMPLT_LIST;
    memcpy(uuid + 2, BASE, 16);
    uuid[2 + 12] = 0x01;
    ok("the advertisement's service", aci_gap_update_adv_data(sizeof uuid, uuid));
}

static uint16_t add_char(uint16_t uuid16, uint8_t props, uint8_t perms, uint8_t events, uint16_t max) {
    Char_UUID_t u;
    memcpy(u.Char_UUID_128, BASE, 16);
    u.Char_UUID_128[12] = (uint8_t)uuid16;
    u.Char_UUID_128[13] = (uint8_t)(uuid16 >> 8);
    uint16_t h = 0;
    ok("a characteristic", aci_gatt_add_char(service, UUID_TYPE_128, &u, max, props, perms, events, 16,
                                             CHAR_VALUE_LEN_VARIABLE, &h));
    return h;                           // the declaration: the value is the next handle, its CCCD the one after
}

static void status_set(void) {
    const char *s = craft_device()->what;
    aci_gatt_update_char_value(service, h_status, 0, (uint8_t)strlen(s), (const uint8_t *)s);
}

bool ble_init(void) {
    ble_in.sink = ble_sink;
    ble_in.trusted = true;              // only an encrypted link writes the command: see above
    started = ble_glue_start();
    if (started) return false;

    // A public address from the chip's 64-bit unique number: ST's company number above, the device's own below
    const volatile uint32_t *uid64 = (const volatile uint32_t *)UID64_BASE;
    const uint32_t udn = uid64[0], company = uid64[1] >> 8;
    const uint8_t addr[6] = { (uint8_t)udn, (uint8_t)(udn >> 8), (uint8_t)(udn >> 16),
                              (uint8_t)company, (uint8_t)(company >> 8), (uint8_t)(company >> 16) };
    ok("the address", aci_hal_write_config_data(CONFIG_DATA_PUBLIC_ADDRESS_OFFSET, 6, addr));
    const uint8_t *keys = ble_glue_root_keys();
    ok("the identity root key", aci_hal_write_config_data(CONFIG_DATA_IR_OFFSET, 16, keys));
    ok("the encryption root key", aci_hal_write_config_data(CONFIG_DATA_ER_OFFSET, 16, keys + 16));
    ok("GATT", aci_gatt_init());
    const char *name = id_ble_name();
    const uint8_t name_len = (uint8_t)strlen(name);
    uint16_t gap, h_name, h_appearance;
    if (ok("GAP", aci_gap_init(GAP_PERIPHERAL_ROLE, PRIVACY_DISABLED, name_len, &gap, &h_name, &h_appearance)))
        ok("the device name", aci_gatt_update_char_value(gap, h_name, 0, name_len, (const uint8_t *)name));
    ok("the IO capability", aci_gap_set_io_capability(IO_CAP_NO_INPUT_NO_OUTPUT));
    ok("the pairing", aci_gap_set_authentication_requirement(BONDING, MITM_PROTECTION_NOT_REQUIRED, SC_PAIRING_ONLY,
                                                             KEYPRESS_NOT_SUPPORTED, 16, 16,
                                                             USE_FIXED_PIN_FOR_PAIRING_FORBIDDEN, 0, GAP_PUBLIC_ADDR));

    Service_UUID_t su;
    memcpy(su.Service_UUID_128, BASE, 16);
    su.Service_UUID_128[12] = 0x01;
    // The service, 3 characteristics of 2 records each, the response's CCCD: 8 records
    ok("the service", aci_gatt_add_service(UUID_TYPE_128, &su, PRIMARY_SERVICE, 8, &service));
    h_command = add_char(0x0002, CHAR_PROP_WRITE | CHAR_PROP_WRITE_WITHOUT_RESP, ATTR_PERMISSION_ENCRY_WRITE,
                         GATT_NOTIFY_ATTRIBUTE_WRITE, CHUNK);
    h_response = add_char(0x0003, CHAR_PROP_NOTIFY, ATTR_PERMISSION_NONE, 0, CHUNK);
    h_status = add_char(0x0005, CHAR_PROP_READ, ATTR_PERMISSION_NONE, 0, 64);
    status_set();
    advertise();
    return !failed;
}

static uint8_t paired(void) {
    static Bonded_Device_Entry_t list[(BLE_EVT_MAX_PARAM_LEN - 5) / sizeof(Bonded_Device_Entry_t)];
    uint8_t n = 0;
    if (aci_gap_get_bonded_devices(&n, list) != BLE_STATUS_SUCCESS) return 0;
    return n;
}

void ble_status(char *out, size_t n) {
    if (started == 0xff)
        snprintf(out, n, "bluetooth off: the radio's clocks did not start\n");
    else if (started)
        snprintf(out, n, "bluetooth off: the stack did not start (0x%02x)\n", started);
    else if (failed)
        snprintf(out, n, "bluetooth: the stack refused %s (0x%02x)\n", failed, failed_status);
    else if (con == NO_LINK)
        snprintf(out, n, "bluetooth: advertising as %s, %u paired\n", id_ble_name(), paired());
    else
        snprintf(out, n, "bluetooth: connected as %s, %s, MTU %u%s\n", id_ble_name(),
                 secure ? "encrypted (LE Secure Connections)" : "not encrypted yet", mtu,
                 notify_on ? "" : ", no notifications asked");
}

void ble_forget(void) {
    if (started) return;
    aci_gap_clear_security_db();
}

static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static void connected(uint16_t handle) {
    con = handle;
    mtu = 23;
    secure = notify_on = tx_blocked = false;
}

static void on_vendor(uint16_t code, const uint8_t *p) {
    switch (code) {
    case ACI_GATT_ATTRIBUTE_MODIFIED_VSEVT_CODE: {
        // the link, the attribute, the offset, the length, the bytes
        const uint16_t attr = u16(p + 2), len = u16(p + 6);
        const uint8_t *d = p + 8;
        if (attr == h_response + 2 && len >= 1) {
            notify_on = d[0] & 1;
            send_some();
        } else if (attr == h_command + 1 && secure) {
            for (uint16_t i = 0; i < len; i++) rx_put(d[i]);
            // BLE terminal apps send no newline: every write ends a line
            if (len && d[len - 1] != '\n' && d[len - 1] != '\r') rx_put('\n');
        }
        break;
    }
    case ACI_ATT_EXCHANGE_MTU_RESP_VSEVT_CODE: {
        const uint16_t m = u16(p + 2);
        mtu = m < 23 ? 23 : m > MTU ? MTU : m;
        break;
    }
    case ACI_GATT_TX_POOL_AVAILABLE_VSEVT_CODE:
        tx_blocked = false;
        send_some();
        break;
    case ACI_GAP_BOND_LOST_VSEVT_CODE:
        aci_gap_allow_rebond(con);      // the peer kept a bond this board forgot (++ble forget): pair again
        break;
    default:
        break;
    }
}

static void on_event(const uint8_t *e) {
    const uint8_t code = e[0], *p = e + 2;
    switch (code) {
    case HCI_LE_META_EVT_CODE:
        if ((p[0] == HCI_LE_CONNECTION_COMPLETE_SUBEVT_CODE ||
             p[0] == HCI_LE_ENHANCED_CONNECTION_COMPLETE_SUBEVT_CODE ||
             p[0] == HCI_LE_ENHANCED_CONNECTION_COMPLETE_V2_SUBEVT_CODE) && p[1] == 0)
            connected(u16(p + 2));
        break;
    case HCI_DISCONNECTION_COMPLETE_EVT_CODE:
        if (p[0] == 0 && u16(p + 1) == con) {
            con = NO_LINK;
            notify_on = secure = tx_blocked = false;
            tx_head = tx_tail = 0;
            ble_in.len = 0;
            ble_in.escape = false;
            advertise();
        }
        break;
    case HCI_ENCRYPTION_CHANGE_EVT_CODE:
        // Only LE Secure Connections pairs here, and only its keys are kept: any encrypted link is one
        if (p[0] == 0 && u16(p + 1) == con) secure = p[3] != 0;
        break;
    case 0xff:                          // ST's own events: a 16-bit code, then its parameters
        on_vendor(u16(p), p + 2);
        break;
    default:
        break;
    }
}

void ble_poll(void) {
    if (started) return;
    ble_glue_poll(con != NO_LINK);
    for (uint8_t *e; ble_glue_event(&e);) {
        on_event(e);
        ble_glue_event_done();
    }
    while (rx_tail != rx_head) {
        uint8_t ch = rx[rx_tail];
        rx_tail = (rx_tail + 1) % sizeof rx;
        craft_feed(&ble_in, ch);
    }
}
