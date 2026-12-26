# hello-stm32wba

hello for ST's NUCLEO-WBA55CG, to try craftcore with: `++blink`, `++button`, `++pin`, `++adc`, `++watch` and `++note` (an event into
the log, `++log`), and every other line answered with "hello, ".

Build it as [fw-stm32wba's README](../../fw-stm32wba/README.md) says and write `build/hello.elf` with OpenOCD through
the board's own ST-LINK, then open the board's serial port (*STLINK-V3*) at 115200 baud. The button is B1 (PC13).
