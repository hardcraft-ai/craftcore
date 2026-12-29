# SPDX-License-Identifier: Apache-2.0
# craftcore for ST's STM32WL3 (the NUCLEO-WL33CC1 so far). Configure with fw-stm32wl3/toolchain.cmake, include this file
# after project() and call
#
#     add_executable(mydevice src/main.c ...)
#     craft_firmware(mydevice VERSION 0.1.0)
#
# The line protocol runs on a UART, which on this board is the serial port of its own ST-LINK (115200 baud). The target
# gets identity, the watchdog and the LED. A program is installed through the debug port: <target>.bin or <target>.hex.
#
#   CRAFT_BOARD   the board: nucleo_wl33cc1 (the default), or a name of your own
#   CRAFT_LED     the LED's pin, e.g. PB4, or PB4- for one that lights when the pin is low; empty for none
#   CRAFT_BUTTON  the button's pin, e.g. PA0, or PA0- for one that is low when pressed; empty for none
#   CRAFT_LOG     where the log of events is (++log): flash (the last 4 kB of it, the default), ram (the newest 8, over a
#                 restart but not a power cut) or off
#   CRAFT_UART    the UART's TX and RX pins, e.g. PA1,PA15 (any the chip has on USART1)
#
# What the build fetches (not kept in this repository; see NOTICE): Arm's CMSIS core headers and ST's device headers for
# the STM32WL3, each at a fixed release, checked against its SHA-256.

set(CRAFTCORE_STM32WL3 ${CMAKE_CURRENT_LIST_DIR})
set(CRAFTCORE_COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
set(CRAFT_BOARD "nucleo_wl33cc1" CACHE STRING "nucleo_wl33cc1, or a name of your own")
set(CRAFT_CHIP "stm32wl33cc" CACHE STRING "stm32wl33cc")
set(CRAFT_LED "PB4-" CACHE STRING "LED pin (PB4, or PB4- when it lights low); empty for none")
set(CRAFT_BUTTON "PA0-" CACHE STRING "Button pin (PA0, or PA0- when it is low pressed); empty for none")
set(CRAFT_LOG "flash" CACHE STRING "The log of events: flash, ram or off")
set(CRAFT_UART "PA1,PA15" CACHE STRING "UART TX,RX pins")

if(CRAFT_CHIP STREQUAL "stm32wl33cc")
    set(CHIP_FLASH_KB 256)
    set(CHIP_RAM 32K)
    set(CHIP_DEFINE STM32WL3XX)
else()
    message(FATAL_ERROR "CRAFT_CHIP '${CRAFT_CHIP}': stm32wl33cc")
endif()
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
set(WL3_CPU -mcpu=cortex-m0plus -mthumb)

include(${CMAKE_CURRENT_LIST_DIR}/../common/ramrun.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../common/modules.cmake)
include(FetchContent)
FetchContent_Declare(cmsis_core
    URL https://github.com/ARM-software/CMSIS_6/archive/refs/tags/v6.1.0.tar.gz
    URL_HASH SHA256=d8a044e4b50b7112476d6855a12c729ae2b70b3f77a2a038c23890e9a3515973 SOURCE_SUBDIR none)
FetchContent_Declare(cmsis_wl3
    URL https://github.com/STMicroelectronics/cmsis-device-wl3/archive/refs/tags/v1.6.0.tar.gz
    URL_HASH SHA256=5a0a9c57805c9892a19549fdcc03afdad6822f77738a672e786668c8af9c81a3 SOURCE_SUBDIR none)
FetchContent_MakeAvailable(cmsis_core cmsis_wl3)

function(craft_wl3_pin OUT NAME)
    if(NOT NAME MATCHES "^P([AB])([0-9]+)$")
        message(FATAL_ERROR "${NAME}: a pin like PB4")
    endif()
    set(N ${CMAKE_MATCH_2})
    string(FIND "AB" ${CMAKE_MATCH_1} PORT)
    math(EXPR N "${PORT} * 16 + ${N}")
    set(${OUT} ${N} PARENT_SCOPE)
endfunction()

function(craft_firmware TARGET)
    cmake_parse_arguments(CF "" "VERSION" "" ${ARGN})
    if(NOT CF_VERSION)
        message(FATAL_ERROR "craft_firmware(${TARGET} VERSION x.y.z)")
    endif()

    set(PIN_DEFS "")
    if(CRAFT_BUTTON)
        string(REGEX REPLACE "-$" "" BUTTON ${CRAFT_BUTTON})
        list(APPEND PIN_DEFS CRAFT_BUTTON="${BUTTON}")
        if(CRAFT_BUTTON MATCHES "-$")
            list(APPEND PIN_DEFS CRAFT_BUTTON_LOW=1)
        endif()
    endif()
    if(CRAFT_LED)
        string(REGEX REPLACE "-$" "" LED ${CRAFT_LED})
        craft_wl3_pin(N ${LED})
        list(APPEND PIN_DEFS CRAFT_LED_PIN=${N})
        if(CRAFT_LED MATCHES "-$")
            list(APPEND PIN_DEFS CRAFT_LED_LOW=1)
        endif()
    endif()
    if(NOT CRAFT_UART MATCHES "^(P[AB][0-9]+),(P[AB][0-9]+)$")
        message(FATAL_ERROR "CRAFT_UART '${CRAFT_UART}': TX and RX pins, like PA1,PA15")
    endif()
    set(RX ${CMAKE_MATCH_2})
    craft_wl3_pin(N ${CMAKE_MATCH_1})
    list(APPEND PIN_DEFS CRAFT_TX_PIN=${N})
    craft_wl3_pin(N ${RX})
    list(APPEND PIN_DEFS CRAFT_RX_PIN=${N})

    configure_file(${CRAFTCORE_STM32WL3}/link.ld.in ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld @ONLY)
    craft_ram_run(${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    target_sources(${TARGET} PRIVATE
        ${CRAFTCORE_COMMON}/line.c ${CRAFTCORE_COMMON}/id.c ${CRAFTCORE_COMMON}/hal.c
        ${CRAFTCORE_COMMON}/log.c ${CRAFTCORE_STM32WL3}/src/log.c
        ${CRAFTCORE_STM32WL3}/src/startup.c ${CRAFTCORE_STM32WL3}/src/stm32wl3.c ${CRAFTCORE_STM32WL3}/src/pins.c
        ${CRAFTCORE_STM32WL3}/src/uart.c ${CRAFTCORE_STM32WL3}/src/periph.c ${CRAFTCORE_STM32WL3}/src/radio.c)
    target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON} ${CRAFTCORE_STM32WL3}/src)
    target_include_directories(${TARGET} SYSTEM PRIVATE ${cmsis_wl3_SOURCE_DIR}/Include ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include)
    target_compile_definitions(${TARGET} PRIVATE
        CRAFT_VERSION="${CF_VERSION}" CRAFT_FW="fw-stm32wl3" CRAFT_TARGET="${CRAFT_BOARD}" CRAFT_RADIO=0 CRAFT_UARTS=1
        CRAFT_PINS=32 ${CHIP_DEFINE} CRAFT_CHIP_PINS="pins_${CRAFT_CHIP}.h" ${PIN_DEFS} ${LOG_DEFS})
    target_compile_options(${TARGET} PRIVATE ${WL3_CPU} -Os -g -ffunction-sections -fdata-sections -std=gnu11 -Wall)
    target_link_options(${TARGET} PRIVATE ${WL3_CPU} -nostartfiles --specs=nano.specs --specs=nosys.specs
        -T${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld -Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,--print-memory-usage
        -Wl,-Map=${TARGET}.map)
    set_target_properties(${TARGET} PROPERTIES CRAFT_CPU "${WL3_CPU}" SUFFIX ".elf" LINK_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    add_custom_command(TARGET ${TARGET} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary ${TARGET}.elf ${TARGET}.bin
        COMMAND ${CMAKE_OBJCOPY} -O ihex ${TARGET}.elf ${TARGET}.hex
        COMMAND ${CMAKE_SIZE} ${TARGET}.elf
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endfunction()
