# STM32WBA55 notes

- **The core is behind access port 1.** A generic Cortex-M setup on AP 0 reads a part number of 0; with `-ap-num 1`
  the Cortex-M33 (CPUID 0x410FD214) answers. `target/stm32wbax.cfg` knows this.
- OpenOCD 0.12.0 as most systems package it has no flash driver for the family; xPack OpenOCD 0.12.0-7 has one.
- DBGMCU IDCODE 0x20006492 on our board: device 0x492, revision 0x2000. Flash 1 MB in one bank of 8 kB pages, RAM
  128 kB. The 96-bit unique number is at 0x0FF90700.
- The board's virtual serial port is **USART1** on PB12 (TX, AF7) and PA8 (RX, AF7). The user manual's table names
  LPUART1; the pins and the working port say USART1.
- LEDs LD1 PB4 (blue), LD2 PB11 (green), LD3 PB8 (red), lit by a low pin. Buttons B1 PC13, B2 PB6, B3 PB7, each to
  ground when pressed: use a pull-up.
- `++pin PB6 up` on button B2 answers the old level: the reply is read at once, before the internal pull has
  charged the button's line (a filter capacitor on it, by how it behaves). Read the pin again a moment later; the
  suites do.
- After reset the chip runs from HSI16 in voltage range 2. We go to range 1 (PWR_VOSR, wait for VOSRDY), two flash
  wait states, PLL1 from HSI16 (M 1, N 12, R 2: VCO 192 MHz, 96 MHz out). The clock may rise by at most 43 MHz in one
  step: switch with PLL1RCLKPRE set (divided, three steps) and clear it after, waiting for PLL1RCLKPRERDY. HPRE5
  (AHB5 at most 32 MHz, and at least 16 MHz while the radio runs) is written before the switch and takes effect with
  it: 96 / 3.
- The ADC is ADC4, nearer the STM32G0's ADC than the STM32H5's: CHSELR as a bitmap, oversampling in CFGR2, one
  sampling time for all, but no CCRDY flag to wait for after CHSELR, an LDORDY flag for its regulator instead of a
  wait, and its kernel clock chosen in RCC_CCIPR3 (HSI16 here). VREFINT is its input 0, VCORE 12. VREFINT_CAL (at
  3.0 V) sits at 0x0BF907A5, an odd address: read as two bytes.
- GPIOH is at GPIOA + 0x1C00, so the port address is still GPIOA + 0x400 × port.

## The radio (CRAFT_RADIO154)

- RM0493 documents the radio's power, clocks and memories, not its registers (a 4 kB block at 0x48020000). ST's link
  layer library drives it. Its raw 802.15.4 interface (`st_802154_ral_*`, in `LinkLayer_802_15_4_V3_0.a` itself) is
  enough for `++radio`; ST's MAC library above it is not needed.
- The library asks the platform for the `LINKLAYER_PLAT_*` calls (ll_glue.c) and a few an application gives
  (`ll_sys_config_params`, `ll_sys_schedule_bg_process`, ...). Its background work runs from `craft_poll()`.
- Two interrupts: RADIO (66) at the top priority, and a second, lower one the library triggers by software; ST's
  examples use HASH (61), which nothing else here uses.
- ST's headers need `MAC` and `MAC_LAYER` defined, as ST builds its 802.15.4 examples, or they stop at an `#error`
  about the configurable library; `OPENTHREAD_CONFIG_FILE` keeps `ll_sys_startup.c` from wanting ST's MAC.
- Order: `st_802154_ral_init()` first, then `ll_sys_thread_init()`. The other way round the library's timer pool is
  not set up yet and the deep-sleep set-up dereferences a null timer (a bus fault at 0x17).
- The frame length given to `st_802154_ral_transmit()`, and the one received, count the two bytes of the FCS.
- HSE32 must run before the radio's baseband clock is turned on (`BBCLKEN`); its trim is 0x0C, as ST's examples set
  when the chip's OTP holds none. The sleep timer runs from LSE (the board's 32.768 kHz crystal), LSI if it does not
  start; the RNG takes the same clock.
- The energy scan: `st_802154_ral_energy_detection()` answers once per request, after the time asked (in ms), with
  a value its headers call the strongest RSSI. It is not: as a byte it is an IEEE 802.15.4 ED level, 0 to 255 in 40
  steps of 1 dB (6, 12, 19 ... 249, 255), read wrongly as dBm when taken as a signed byte. Against the RSSI of frames
  heard on the same channel (two routers at -66 and -86 dBm, levels 217-224 and 70-89), level 0 is about -100 dBm,
  so the scale ends at -60 dBm: a stronger signal reads -60. `++radio scan` asks one detection every 2 ms of the time
  given and reports the strongest and the mean in dBm. `st_802154_ral_get_rssi()` gives the last frame's RSSI.
- A frame with a bad CRC comes with 0 dBm.

## Bluetooth LE (CRAFT_BLE)

- ST's host stack (`stm32wba_ble_stack_full.a`) with the basic link layer (`LinkLayer_BLE_Basic_V3_0.a`), as ST's
  peripheral examples link them. The host asks the platform for AES-128 (ECB, CMAC), P-256 on the PKA, random
  numbers, a few timers, a store for its bonds and a sink for its events (`bleplat.h`, `BLECB_Indication()`):
  `src/ble_glue.c`. CCM is not asked for: the controller encrypts the link.
- `BLE` and `BLE_LL` must both be defined: `BLE_LL` turns on `SUPPORT_BLE` in the link layer's headers, without
  which `ll_sys_startup.c` leaves out `ll_sys_ble_cntrl_init()` and the link fails.
- The commands (`aci_gap_init()` and the rest) are not in the library under those names: `ble/stack/include/auto/
  ble_wrap.c` maps them onto the library's upper-case ones. Its headers take `__PACKED_STRUCT` from CMSIS without
  including it, so it is built with `-include cmsis_compiler.h`. `ble_bufsize.h` needs `DIVC()` from the application.
- Events come as HCI event packets: 0x04, the code, the length, the parameters. ST's own events are code 0xFF with a
  16-bit code first (0x0C01 an attribute written, 0x0C03 the MTU agreed, 0x0C16 room again for notifications, 0x0405
  a peer that kept a bond the board forgot). They are copied into a ring as they come and handled from `craft_poll()`.
- A characteristic's handle from `aci_gatt_add_char()` is its declaration: the value is the next handle, the CCCD the
  one after.
- `aci_gap_set_discoverable()` puts in the flags and the name given; `aci_gap_update_adv_data()` adds the service by
  its AD type. Flags, an 8-character name and the 128-bit service fill the 31 bytes exactly.
- The PKA: a peer's public key is checked to be on the curve before the Diffie-Hellman multiplication (a point off it
  trips the PKA's tamper guard, and would leak the key). R² mod p for the check is worked out once. The PKA is turned
  off between jobs; turning it on clears its RAM again, which needs the RNG's clock.
- The flash's last page holds a mark, the identity and encryption root keys (random, made at the first start) and the
  stack's bond buffer. It is written only while no peer is connected: erasing a page stops the core for milliseconds,
  which a connection would not survive. The link script gives the program 1016 kB.
- When a central closes the link, `++ble` asked over the serial port goes on saying `connected` for about half a
  second (0.53 s in the suite's runs) before it is `advertising` again: the link ends on the board's side when the
  controller reports it. A test that asks right after a connection waits for the state (`ble until=advertising`).

## The reset flags (++last)

- RCC_CSR keeps a flag for each kind of reset until RMVF clears them; they are read once at the start and cleared,
  so `++last` tells of this start alone. A watchdog's or a software reset pulls the reset pin too, so PINRSTF is set
  with them: the pin is the cause only when no other flag is. A program written by OpenOCD starts after a software
  reset (its `reset` through SYSRESETREQ).
- Read on a NUCLEO-WBA55CG: 0x24000000 after the watchdog, 0x04000000 after the reset button, 0x14000000 (software and
  the pin, no BORRSTF) after its USB was plugged in. Plugged in, `++last` thus says a software reset and not power on.
  The likely reason is the board's ST-LINK (V3J13), which would reset the chip as it starts, after a first start had
  read and cleared the power-on flag; that first start has not been seen.
- The ST-LINK's reset line does not reach the chip on that board: held low for 4 s by OpenOCD, the program ran on. The
  test library's `reset_pin` does not work there; OpenOCD's reset through the core does.
- The independent watchdog runs from LSI, 32 kHz, 4000 steps of a millisecond: the chip started again some 3.98 s after
  `++hang` as the library times it (from the command sent through ssh, less `++up`), the same in every run.
