// SPDX-License-Identifier: Apache-2.0
// The USB serial port of an nRF52840 or nRF5340 through TinyUSB: one CDC interface, the descriptors, the USB power events, and
// the calls nrf52.c makes.
//
// USB ID 1915:520F, the one Nordic's own examples give a CDC serial port; the product name is "Hardcraft <device>"
// and the serial number the chip's device id, as in ++id. A product of its own wants an ID of its own.
#include <string.h>

#include "craft.h"
#include "id.h"
#include "nrf52.h"
#include "tusb.h"

#define VID 0x1915
#define PID 0x520F

volatile bool usb_touch_1200;

void USBD_IRQHandler(void) { tud_int_handler(0); }
uint32_t tusb_time_millis_api(void) { return craft_ms(); }

// TinyUSB's driver is told of the USB supply by these calls; the POWER peripheral raises them as events (on the
// nRF5340 the USB regulator, a peripheral and an interrupt of its own)
void tusb_hal_nrf_power_event(uint32_t event);
enum { USB_DETECTED, USB_REMOVED, USB_READY };
#ifdef NRF5340_XXAA_APPLICATION
#define USB_SUPPLY NRF_USBREGULATOR
#define USB_SUPPLY_IRQn USBREGULATOR_IRQn
#define USB_SUPPLY_IRQHandler USBREGULATOR_IRQHandler
#define USB_INTENSET (USBREG_INTENSET_USBDETECTED_Msk | USBREG_INTENSET_USBREMOVED_Msk | USBREG_INTENSET_USBPWRRDY_Msk)
#define USB_VBUS USBREG_USBREGSTATUS_VBUSDETECT_Msk
#define USB_OUTRDY USBREG_USBREGSTATUS_OUTPUTRDY_Msk
#else
#define USB_SUPPLY NRF_POWER
#define USB_SUPPLY_IRQn POWER_CLOCK_IRQn
#define USB_SUPPLY_IRQHandler POWER_CLOCK_IRQHandler
#define USB_INTENSET (POWER_INTENSET_USBDETECTED_Msk | POWER_INTENSET_USBREMOVED_Msk | POWER_INTENSET_USBPWRRDY_Msk)
#define USB_VBUS POWER_USBREGSTATUS_VBUSDETECT_Msk
#define USB_OUTRDY POWER_USBREGSTATUS_OUTPUTRDY_Msk
#endif
void USB_SUPPLY_IRQHandler(void) {
    if (USB_SUPPLY->EVENTS_USBDETECTED) { USB_SUPPLY->EVENTS_USBDETECTED = 0; tusb_hal_nrf_power_event(USB_DETECTED); }
    if (USB_SUPPLY->EVENTS_USBREMOVED) { USB_SUPPLY->EVENTS_USBREMOVED = 0; tusb_hal_nrf_power_event(USB_REMOVED); }
    if (USB_SUPPLY->EVENTS_USBPWRRDY) { USB_SUPPLY->EVENTS_USBPWRRDY = 0; tusb_hal_nrf_power_event(USB_READY); }
}

static const tusb_desc_device_t device_desc = {
    .bLength = sizeof(tusb_desc_device_t), .bDescriptorType = TUSB_DESC_DEVICE, .bcdUSB = 0x0200,
    // a composite device's class, as a CDC interface pair announces itself with an interface association
    .bDeviceClass = TUSB_CLASS_MISC, .bDeviceSubClass = MISC_SUBCLASS_COMMON, .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE, .idVendor = VID, .idProduct = PID, .bcdDevice = 0x0100,
    .iManufacturer = 1, .iProduct = 2, .iSerialNumber = 3, .bNumConfigurations = 1,
};
const uint8_t *tud_descriptor_device_cb(void) { return (const uint8_t *)&device_desc; }

enum { ITF_CDC, ITF_CDC_DATA, ITF_COUNT };
#define CONFIG_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN)
static const uint8_t config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, CONFIG_LEN, 0x00, 100),
    TUD_CDC_DESCRIPTOR(ITF_CDC, 4, 0x81, 8, 0x02, 0x82, 64),
};
const uint8_t *tud_descriptor_configuration_cb(uint8_t index) { (void)index; return config_desc; }

// Strings as USB has them: a length, a type, then UTF-16 (ASCII here)
const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    static uint16_t d[40];
    char product[40];
    const char *s;
    (void)langid;
    switch (index) {
    case 0: d[1] = 0x0409; d[0] = (TUSB_DESC_STRING << 8) | 4; return d;
    case 1: s = "Hardcraft"; break;
    case 2: s = product; strcpy(product, "Hardcraft "); strncat(product, craft_device()->name, sizeof product - 11); break;
    case 3: s = id_serial(); break;
    case 4: s = "craftcore serial"; break;
    default: return NULL;
    }
    size_t n = strlen(s);
    if (n > 39) n = 39;
    for (size_t i = 0; i < n; i++) d[1 + i] = (uint8_t)s[i];
    d[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * n + 2));
    return d;
}

// The 1200 baud touch: the host opens the port at 1200 baud and drops DTR
void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts) {
    (void)rts;
    cdc_line_coding_t c;
    tud_cdc_n_get_line_coding(itf, &c);
    if (!dtr && c.bit_rate == 1200) usb_touch_1200 = true;
}

#if CRAFT_BLE
#include "craft_ble.h"
#include "nrf_soc.h"
void usb_soc_event(uint32_t id) {
    if (id == NRF_EVT_POWER_USB_DETECTED) tusb_hal_nrf_power_event(USB_DETECTED);
    else if (id == NRF_EVT_POWER_USB_REMOVED) tusb_hal_nrf_power_event(USB_REMOVED);
    else if (id == NRF_EVT_POWER_USB_POWER_READY) tusb_hal_nrf_power_event(USB_READY);
}
#endif

void usb_init(void) {
    NVIC_SetPriority(USBD_IRQn, 2);     // a priority the SoftDevice leaves to programs
    tud_init(0);
    uint32_t s;
#if CRAFT_BLE
    if (ble_enabled()) {
        // POWER belongs to the SoftDevice now: it reports the supply as SoC events, which ble_poll() hands on
        sd_power_usbdetected_enable(1);
        sd_power_usbremoved_enable(1);
        sd_power_usbpwrrdy_enable(1);
        sd_power_usbregstatus_get(&s);
    } else
#endif
    {
        USB_SUPPLY->INTENSET = USB_INTENSET;
        NVIC_SetPriority(USB_SUPPLY_IRQn, 7);
        NVIC_EnableIRQ(USB_SUPPLY_IRQn);
        s = USB_SUPPLY->USBREGSTATUS;
    }
    // The supply is usually there already, from before the program started: no event comes for it, so tell now
    if (s & USB_VBUS) tusb_hal_nrf_power_event(USB_DETECTED);
    if (s & USB_OUTRDY) tusb_hal_nrf_power_event(USB_READY);
}

void usb_poll(void) { tud_task(); }

int usb_read(uint8_t *buf, uint32_t max) { return tud_cdc_available() ? (int)tud_cdc_read(buf, max) : 0; }

// Waits for room while a host is there to take it, for at most a quarter of a second each time: a port that nobody
// reads must not stop the device
void usb_write(const void *data, uint32_t n) {
    const uint8_t *p = data;
    uint32_t t = craft_ms();
    while (n && tud_cdc_connected() && craft_ms() - t < 250) {
        uint32_t k = tud_cdc_write(p, n);
        p += k;
        n -= k;
        if (k) t = craft_ms();
        tud_cdc_write_flush();
        if (n) tud_task();
    }
    tud_cdc_write_flush();
}

void usb_disconnect(void) { tud_disconnect(); }
