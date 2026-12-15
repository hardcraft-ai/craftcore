# Module bench · Pico: connections

Made from [wiring.toml](wiring.toml) with Hardcraft wiring 1, 2026-12-16. Do not edit: change wiring.toml and run the tool again.

| Net | Wire | Controller | Modules |
|---|---|---|---|
| IRTX_5V | red | 39 VSYS | IR out 5V |
| IRTX_GND | black | 38 GND | IR out GND |
| IR_TX | purple | 34 GP28 | IR out SIG |
| OLED_GND | black | 33 AGND | OLED GND |
| OLED_3V3 | orange | 36 3V3 | OLED VCC |
| OLED_SCL | yellow | 32 GP27 | OLED SCL |
| OLED_SDA | blue | 31 GP26 | OLED SDA |
| RADAR_5V | red | 40 VBUS | Radar VCC |
| RADAR_GND | black | 28 GND | Radar GND |
| RADAR_RX | white | 27 GP21 | Radar TX |
| RADAR_TX | green | 26 GP20 | Radar RX |
| BME_PWR | orange | 4 GP2 | BME280 VIN |
| BME_GND | black | 3 GND | BME280 GND |
| BME_SCL | yellow | 2 GP1 | BME280 SCL |
| BME_SDA | blue | 1 GP0 | BME280 SDA |
| BH_GND | black (qwiic cable) | 8 GND | BH1750 GND (black in its Qwiic cable) |
| BH_PWR | red (qwiic cable) | 7 GP5 | BH1750 V+ (red in its Qwiic cable) |
| BH_SDA | blue (qwiic cable) | 6 GP4 | BH1750 SDA (blue in its Qwiic cable) |
| BH_SCL | yellow (qwiic cable) | 5 GP3 | BH1750 SCL (yellow in its Qwiic cable) |
| SHT_SCL | yellow (grove cable) | 16 GP12 | SHT40 SCL (yellow in its Grove cable) |
| SHT_SDA | white (grove cable) | 15 GP11 | SHT40 SDA (white in its Grove cable) |
| SHT_PWR | red (grove cable) | 14 GP10 | SHT40 VCC (red in its Grove cable) |
| SHT_GND | black (grove cable) | 13 GND | SHT40 GND (black in its Grove cable) |
| IR_RX | grey | 19 GP14 | IR in OUT |
| IRRX_GND | black | 18 GND | IR in GND |
| IRRX_PWR | orange | 17 GP13 | IR in VS |

## Parts

| Part | Module | Pin order |
|---|---|---|
| Pico | Pico (Raspberry Pi SC0915) | maker's documentation |
| IR out | IR transmitter | checked on a module |
| OLED | OLED 0.96" (unbranded SSD1306 0.96 inch I2C) | **not checked** |
| Radar | LD2410C (Hi-Link HLK-LD2410C) | maker's documentation |
| BME280 | GY-BME280 (unbranded) | **not checked** |
| BH1750 | BH1750 STEMMA QT (Adafruit 4681) | maker's documentation |
| SHT40 | Grove SHT40 (Seeed Studio 101021032) | checked on a module |
| IR in | TSOP38238 (Vishay TSOP38238) | maker's documentation |

## Checks

- **Check:** OLED: pin order not checked against a real module (order GND VCC SCL SDA from a seller's listing; some lots swap GND and VCC: check the print on yours). Check the print, then set verified
- **Check:** BME280: pin order not checked against a real module (order VIN GND SCL SDA confirmed by a seller; which end VIN is at is not: check the print on yours). Check the print, then set verified
- Female-to-female jumpers; the Grove and Qwiic modules need a cable with loose female ends.
- Build only what you have: each driver works by itself, the order does not matter.
- Point the infrared LEDs at the receiver: what one sends, the other hears.
- LD2410C OUT is left open
- OLED_3V3: about 20 mA of 300 mA the controller's 3V3 gives

## Drivers

For a controller running craftcore's module loader (PORT: its serial port; the files come from
craftcore's examples/modules, built with `-DMODULECRAFT=`):

```sh
insmod.py PORT irtx.cmod pin=GP28     # IR out
insmod.py PORT ssd1306.cmod sda=GP26 scl=GP27     # OLED
insmod.py PORT ld2410.cmod tx=GP20 rx=GP21     # Radar
insmod.py PORT bme280.cmod sda=GP0 scl=GP1 pwr=GP2     # BME280
insmod.py PORT bh1750.cmod sda=GP4 scl=GP3 pwr=GP5     # BH1750
insmod.py PORT sht40.cmod sda=GP11 scl=GP12 pwr=GP10     # SHT40
insmod.py PORT irrx.cmod pin=GP14 pwr=GP13     # IR in
```
