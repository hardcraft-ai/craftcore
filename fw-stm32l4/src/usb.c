// SPDX-License-Identifier: Apache-2.0
// The USB serial port of an STM32L4 through TinyUSB: one CDC interface, the descriptors, and the calls stm32l4.c makes.
//
// USB ID 0483:5740, the one STM32 boards commonly give a serial port; the product name is "Hardcraft <device>" and
// the serial number the chip's unique id, as in ++id. A product of its own wants an ID of its own.
#include <string.h>

#include "craft.h"
#include "id.h"
#include "stm32l4.h"
#include "tusb.h"

#define VID 0x0483
#define PID 0x5740

void USB_IRQHandler(void) { tud_int_handler(0); }
uint32_t tusb_time_millis_api(void) { return craft_ms(); }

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

static bool up;

void usb_init(void) {
    RCC->APB1ENR1 |= RCC_APB1ENR1_PWREN | RCC_APB1ENR1_CRSEN | RCC_APB1ENR1_USBFSEN;
    (void)RCC->APB1ENR1;
    PWR->CR2 |= PWR_CR2_USV;                                        // the USB pins' supply is there: they stay off without this
    // Clocked from the chip's 48 MHz oscillator, which the CRS trims to the host's start-of-frame
    RCC->CRRCR |= RCC_CRRCR_HSI48ON;
    while (!(RCC->CRRCR & RCC_CRRCR_HSI48RDY)) {}
    RCC->CCIPR &= ~RCC_CCIPR_CLK48SEL;
    CRS->CR |= CRS_CR_AUTOTRIMEN | CRS_CR_CEN;
    l4_pin_function(PA(11), 10);
    l4_pin_function(PA(12), 10);
    tud_init(0);
    up = true;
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

bool usb_host(void) { return up && tud_mounted() && !tud_suspended(); }

bool usb_down(void) {
    if (!up) return false;
    up = false;
    tud_disconnect();
    NVIC_DisableIRQ(USB_IRQn);
    tud_deinit(0);
    USB->CNTR = USB_CNTR_FRES | USB_CNTR_PDWN;
    USB->ISTR = 0;
    NVIC_ClearPendingIRQ(USB_IRQn);
    CRS->CR &= ~(CRS_CR_AUTOTRIMEN | CRS_CR_CEN);
    RCC->CRRCR &= ~RCC_CRRCR_HSI48ON;
    return true;
}
