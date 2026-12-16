# The ESP32's parts behind common/hal.h

- **UART:** two (UART1 and 2), on any pins.
- **SPI:** two (SPI2 and 3), on any pins, up to 40 MHz; 64 bytes go at a time, without DMA.
- **PWM:** eight pins at four different frequencies. 13 bits at most: at the 14 the timer has, a duty of 100 % wraps to 0.
- **Analog:** ESP32-S3 GPIO1 to 18, ESP32 GPIO32 to 39 and 0, 2, 4, 12 to 15, 25 to 27, in millivolts by the chip's own
  calibration. The range ends at about 3.1 V: the supply itself reads 3105 mV. Reading disconnects the pin for a moment;
  its pull or level is put back before the measurement.
- **Interrupts** of pins, timers and UARTs run on the core that took them, which is the main task's: hal.c holds them off
  on that core alone, so use it from the main task.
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
tried yet: an update over Bluetooth, the return after five minutes.
