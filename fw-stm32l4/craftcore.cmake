# SPDX-License-Identifier: Apache-2.0
# craftcore for ST's STM32L4 with USB (the STM32L432 so far). Configure with fw-stm32l4/toolchain.cmake, include this
# file after project() and call
#
#     add_executable(mydevice src/main.c ...)
#     craft_firmware(mydevice VERSION 0.1.0)
#
# The line protocol runs on the chip's own USB serial port (PA11, PA12). The target gets identity, the watchdog, the LED,
# and ++dfu: a restart into the chip's USB DFU bootloader in ROM. <target>.bin (for the start of the flash) and
# <target>.hex install over DFU or through the debug port.
#
#   CRAFT_CHIP    stm32l432kb (128 kB of flash, the default) or stm32l432kc (256 kB)
#   CRAFT_BOARD   the board's name in ++fw and ++id (default: stm32l432)
#   CRAFT_LED     the LED's pin, e.g. PA5, or PA5- for one that lights when the pin is low; empty (the default) for none
#   CRAFT_LOG     where the log of events is (++log): flash (the last 4 kB of it, the default), ram (the newest 8, over a
#                 restart but not a power cut) or off
#
# What the build fetches (not kept in this repository; see NOTICE): Arm's CMSIS core headers, ST's device headers for
# the STM32L4 and TinyUSB, each at a fixed release, checked against its SHA-256.

set(CRAFTCORE_STM32L4 ${CMAKE_CURRENT_LIST_DIR})
set(CRAFTCORE_COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
set(CRAFT_BOARD "stm32l432" CACHE STRING "the board's name for ++fw and ++id")
set(CRAFT_CHIP "stm32l432kb" CACHE STRING "stm32l432kb or stm32l432kc")
set(CRAFT_LED "" CACHE STRING "LED pin (PA5, or PA5- when it lights low); empty for none")
set(CRAFT_LOG "flash" CACHE STRING "The log of events: flash, ram or off")
option(CRAFT_LSE "a 32.768 kHz crystal on PC14 and PC15 keeps the time asleep; without one the chip's own oscillator" OFF)

if(CRAFT_CHIP STREQUAL "stm32l432kb")
    set(CHIP_FLASH_KB 128)
elseif(CRAFT_CHIP STREQUAL "stm32l432kc")
    set(CHIP_FLASH_KB 256)
else()
    message(FATAL_ERROR "CRAFT_CHIP '${CRAFT_CHIP}': stm32l432kb or stm32l432kc")
endif()
set(CHIP_RAM 64K)                       # 48 kB and the 16 kB of SRAM2, which follows it
set(CHIP_DEFINE STM32L432xx)
set(CHIP_PINS pins_stm32l432k.h)
if(CRAFT_LOG STREQUAL "flash")
    math(EXPR CHIP_FLASH_KB "${CHIP_FLASH_KB} - 4")
    math(EXPR LOG_AT "${CHIP_FLASH_KB} * 1024")
    set(LOG_DEFS CRAFT_LOG=2 CRAFT_LOG_AT=${LOG_AT}u)
elseif(CRAFT_LOG STREQUAL "ram")
    set(LOG_DEFS CRAFT_LOG=1)
elseif(CRAFT_LOG STREQUAL "off")
    set(LOG_DEFS "")
else()
    message(FATAL_ERROR "CRAFT_LOG '${CRAFT_LOG}': flash, ram or off")
endif()
set(CHIP_FLASH ${CHIP_FLASH_KB}K)
set(L4_CPU -mcpu=cortex-m4 -mthumb -mfloat-abi=hard -mfpu=fpv4-sp-d16)

include(${CMAKE_CURRENT_LIST_DIR}/../common/ramrun.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../common/modules.cmake)
include(FetchContent)
FetchContent_Declare(cmsis_core
    URL https://github.com/ARM-software/CMSIS_6/archive/refs/tags/v6.1.0.tar.gz
    URL_HASH SHA256=d8a044e4b50b7112476d6855a12c729ae2b70b3f77a2a038c23890e9a3515973 SOURCE_SUBDIR none)
FetchContent_Declare(cmsis_l4
    URL https://github.com/STMicroelectronics/cmsis-device-l4/archive/refs/tags/v1.7.4.tar.gz
    URL_HASH SHA256=08e6d46b21cee2b47132c31bc9473c407d136009bf5951031aae141f04da3a05 SOURCE_SUBDIR none)
FetchContent_Declare(tinyusb
    URL https://github.com/hathach/tinyusb/archive/refs/tags/0.18.0.tar.gz
    URL_HASH SHA256=e7fa1bd723213749a0362c79eaccc99e84c8adea8f0a63588c4e4812608b7aa9 SOURCE_SUBDIR none)
FetchContent_MakeAvailable(cmsis_core cmsis_l4 tinyusb)

function(craft_l4_pin OUT NAME)
    if(NOT NAME MATCHES "^P([A-H])([0-9]+)$")
        message(FATAL_ERROR "${NAME}: a pin like PA5")
    endif()
    set(N ${CMAKE_MATCH_2})
    string(FIND "ABCDEFGH" ${CMAKE_MATCH_1} PORT)
    math(EXPR N "${PORT} * 16 + ${N}")
    set(${OUT} ${N} PARENT_SCOPE)
endfunction()

function(craft_firmware TARGET)
    cmake_parse_arguments(CF "" "VERSION" "" ${ARGN})
    if(NOT CF_VERSION)
        message(FATAL_ERROR "craft_firmware(${TARGET} VERSION x.y.z)")
    endif()

    set(PIN_DEFS "")
    if(CRAFT_LED)
        string(REGEX REPLACE "-$" "" LED ${CRAFT_LED})
        craft_l4_pin(N ${LED})
        list(APPEND PIN_DEFS CRAFT_LED_PIN=${N})
        if(CRAFT_LED MATCHES "-$")
            list(APPEND PIN_DEFS CRAFT_LED_LOW=1)
        endif()
    endif()

    set(TUSB ${tinyusb_SOURCE_DIR}/src)
    configure_file(${CRAFTCORE_STM32L4}/link.ld.in ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld @ONLY)
    craft_ram_run(${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    target_sources(${TARGET} PRIVATE
        ${CRAFTCORE_COMMON}/line.c ${CRAFTCORE_COMMON}/id.c ${CRAFTCORE_COMMON}/hal.c
        ${CRAFTCORE_COMMON}/log.c ${CRAFTCORE_STM32L4}/src/log.c
        ${CRAFTCORE_STM32L4}/src/startup.c ${CRAFTCORE_STM32L4}/src/stm32l4.c ${CRAFTCORE_STM32L4}/src/pins.c
        ${CRAFTCORE_STM32L4}/src/uart.c ${CRAFTCORE_STM32L4}/src/periph.c ${CRAFTCORE_STM32L4}/src/usb.c
        ${CRAFTCORE_STM32L4}/src/sleep.c
        ${TUSB}/tusb.c ${TUSB}/common/tusb_fifo.c ${TUSB}/device/usbd.c ${TUSB}/device/usbd_control.c
        ${TUSB}/class/cdc/cdc_device.c ${TUSB}/portable/st/stm32_fsdev/dcd_stm32_fsdev.c)
    target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON} ${CRAFTCORE_STM32L4}/src)
    target_include_directories(${TARGET} SYSTEM PRIVATE ${TUSB} ${cmsis_l4_SOURCE_DIR}/Include ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include)
    target_compile_definitions(${TARGET} PRIVATE
        CRAFT_VERSION="${CF_VERSION}" CRAFT_FW="fw-stm32l4" CRAFT_TARGET="${CRAFT_BOARD}" CRAFT_RADIO=0 CRAFT_UARTS=2
        CRAFT_PINS=128 CRAFT_LSE=$<BOOL:${CRAFT_LSE}> CFG_TUSB_MCU=OPT_MCU_STM32L4 ${CHIP_DEFINE} CRAFT_CHIP_PINS="${CHIP_PINS}" ${PIN_DEFS} ${LOG_DEFS})
    target_compile_options(${TARGET} PRIVATE ${L4_CPU} -Os -g -ffunction-sections -fdata-sections -std=gnu11 -Wall)
    target_link_options(${TARGET} PRIVATE ${L4_CPU} -nostartfiles --specs=nano.specs --specs=nosys.specs
        -T${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld -Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,--print-memory-usage
        -Wl,-Map=${TARGET}.map)
    set_target_properties(${TARGET} PROPERTIES CRAFT_CPU "${L4_CPU}" SUFFIX ".elf" LINK_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    add_custom_command(TARGET ${TARGET} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary ${TARGET}.elf ${TARGET}.bin
        COMMAND ${CMAKE_OBJCOPY} -O ihex ${TARGET}.elf ${TARGET}.hex
        COMMAND ${CMAKE_SIZE} ${TARGET}.elf
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endfunction()
