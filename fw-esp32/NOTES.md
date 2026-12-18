# The ESP32's parts behind common/hal.h

- **UART:** two (UART1 and 2), on any pins; one (UART1) on an ESP32-C3 or C6, which have two in all.
- **SPI:** two (SPI2 and 3), on any pins, up to 40 MHz; 64 bytes go at a time, without DMA.
- **PWM:** eight pins at four different frequencies. 13 bits at most: at the 14 the timer has, a duty of 100 % wraps to 0.
- **Analog:** ESP32-S3 GPIO1 to 18, ESP32 GPIO32 to 39 and 0, 2, 4, 12 to 15, 25 to 27, in millivolts by the chip's own
  calibration. The range ends at about 3.1 V: the supply itself reads 3105 mV. Reading disconnects the pin for a moment;
  its pull or level is put back before the measurement. An ESP32 reads 130 to 150 mV for anything below that, and its
  pins 0, 2, 4, 12 to 15 and 25 to 27 not at all while Wi-Fi is on (an error): measure on GPIO32 to 39.
- **Interrupts** of pins, timers and UARTs run on the core that took them, which is the main task's: hal.c holds them off
  on that core alone, so use it from the main task.
- **Instruction RAM** of an ESP32 is short: with both radios, the UART and SPI a program overflowed it by 2 kB. Wi-Fi's
  fast paths are in flash there (sdkconfig.defaults.esp32), which leaves 23 kB.
- **The loader in an ESP32's ROM** ends a compressed piece by writing the whole of its 32 kB buffer, over what follows
  the piece: after the bootloader that is the stored settings. The console's installer sends an ESP32 its pieces
  uncompressed, at 460800 baud. It also leaves the question for the chip's number (0x14) unanswered.
- **Messages** of ESP-IDF are off. The ESP32-S3's ROM still prints a few lines on the USB port at each start, before
  the program: a reader skips what it did not ask for.

Adafruit's ESP32-S3 Feather: LED GPIO13; power of the STEMMA QT connector and the I2C pull-ups GPIO7 (set it high), SDA
GPIO3, SCL GPIO4, with the board's battery gauge at address 0x36; the RGB LED on GPIO33, its power on GPIO21.

Measured on the Feather: install 291 kB; install from the browser (Chrome on a Mac): 924 kB in 16.0 s, the same again in
1.9 s (1 of 16 pieces written), the Wi-Fi settings kept; an update of 256 kB in 3.2 s and back on trial in 2.1 s; return of an
unconfirmed program at a restart; the watchdog; pulls and levels; ADC; PWM 50 Hz to 100 kHz, 0 and 100 %; a timer at
1 kHz; UART 9600 to 1 M baud in the part's own loopback; SPI 1 to 20 MHz looped through the pin matrix; I2C with the
battery gauge; over Bluetooth from a Mac: pairing, commands, long answers, the bond after a restart; Wi-Fi: joining, a
network that is not there, the settings after a restart and forgetting them, the TCP socket (a line and its answer 4 ms,
at times 100 ms: the radio sleeps between beacons to share with Bluetooth) and the UDP answer, also to a broadcast. Not
tried yet: an update over Bluetooth.

Cytron's Maker ESP32: LED GPIO2, the first of a row of LEDs on GPIO2, 16, 17, 18, 19, 21, 22, 23, 13, 12, 27, 25, 33 and
32 (lit when high); buzzer GPIO15. Its USB bridge (1A86:55D4) loses a packet now and then when flash is read back in
bulk, at any speed from 230400 baud up: read in pieces and compare.

Measured on the Maker ESP32: install with the console's code 937 kB in 36 s, the same again in 1.7 s (1 of 16 pieces),
the Wi-Fi settings kept; an update of 918 kB at 115200 baud in 141 s; a program for another board refused; the return of
an unconfirmed program after five minutes; the watchdog; pulls and levels of every pin; ADC; PWM 50 Hz to 100 kHz, 0 and
100 %; a timer at 1 kHz; UART 9600 to 1 M baud and SPI 1 to 20 MHz looped back inside. Over Bluetooth it is found and its
state read; pairing not tried to the end. Not tried: Wi-Fi on a network, I2C with a device.

ESP32-C3 and ESP32-C6 (built, not yet tried on a board): the line protocol on the chip's own USB serial port, as on an
ESP32-S3. Pins kept from programs: the USB pins and those of the SPI flash, on a C3 GPIO12 to 19, on a C6 GPIO12, 13
and 24 to 30. Analog through the chip's ADC1 (a C3 has ADC2 too, which ESP-IDF does not offer for this). The PWM driver
picks its own clock: a C6 has no APB clock for it.
