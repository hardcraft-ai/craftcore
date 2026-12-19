# SPDX-License-Identifier: Apache-2.0
# craftcore for ST's STM32WBA (the NUCLEO-WBA55CG so far). Configure with fw-stm32wba/toolchain.cmake, include this file
# after project() and call
#
#     add_executable(mydevice src/main.c ...)
#     craft_firmware(mydevice VERSION 0.1.0)
#
# The line protocol runs on a UART, which on this board is the serial port of its own ST-LINK (115200 baud). The target
# gets identity, the watchdog and the LED. A program is installed through the debug port: <target>.bin or <target>.hex.
#
#   CRAFT_BOARD   the board: nucleo_wba55cg (the default), or a name of your own
#   CRAFT_LED     the LED's pin, e.g. PB4, or PB4- for one that lights when the pin is low; empty for none
#   CRAFT_UART    the UART's TX and RX pins, e.g. PB12,PA8 (any the chip has on one UART)
#
# What the build fetches (not kept in this repository; see NOTICE): Arm's CMSIS core headers and ST's device headers for
# the STM32WBA, each at a fixed release, checked against its SHA-256.

set(CRAFTCORE_STM32WBA ${CMAKE_CURRENT_LIST_DIR})
set(CRAFTCORE_COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
set(CRAFT_BOARD "nucleo_wba55cg" CACHE STRING "nucleo_wba55cg, or a name of your own")
set(CRAFT_CHIP "stm32wba55cg" CACHE STRING "stm32wba55cg")
set(CRAFT_LED "PB4-" CACHE STRING "LED pin (PB4, or PB4- when it lights low); empty for none")
set(CRAFT_UART "PB12,PA8" CACHE STRING "UART TX,RX pins")

if(CRAFT_CHIP STREQUAL "stm32wba55cg")
    set(CHIP_FLASH 1M)
    set(CHIP_RAM 128K)
    set(CHIP_DEFINE STM32WBA55xx)
else()
    message(FATAL_ERROR "CRAFT_CHIP '${CRAFT_CHIP}': stm32wba55cg")
endif()
set(WBA_CPU -mcpu=cortex-m33 -mthumb -mfpu=fpv5-sp-d16 -mfloat-abi=hard)

include(${CMAKE_CURRENT_LIST_DIR}/../common/ramrun.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../common/modules.cmake)
include(FetchContent)
FetchContent_Declare(cmsis_core
    URL https://github.com/ARM-software/CMSIS_6/archive/refs/tags/v6.1.0.tar.gz
    URL_HASH SHA256=d8a044e4b50b7112476d6855a12c729ae2b70b3f77a2a038c23890e9a3515973 SOURCE_SUBDIR none)
FetchContent_Declare(cmsis_wba
    URL https://github.com/STMicroelectronics/cmsis-device-wba/archive/refs/tags/v1.11.0.tar.gz
    URL_HASH SHA256=52d248f9fb6a33c665d7f0d6a7e4e1d3e3d64eaba10da4ec254faca5ec5710d4 SOURCE_SUBDIR none)
FetchContent_MakeAvailable(cmsis_core cmsis_wba)

function(craft_wba_pin OUT NAME)
    if(NOT NAME MATCHES "^P([A-H])([0-9]+)$")
        message(FATAL_ERROR "${NAME}: a pin like PB4")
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
        craft_wba_pin(N ${LED})
        list(APPEND PIN_DEFS CRAFT_LED_PIN=${N})
        if(CRAFT_LED MATCHES "-$")
            list(APPEND PIN_DEFS CRAFT_LED_LOW=1)
        endif()
    endif()
    if(NOT CRAFT_UART MATCHES "^(P[A-H][0-9]+),(P[A-H][0-9]+)$")
        message(FATAL_ERROR "CRAFT_UART '${CRAFT_UART}': TX and RX pins, like PB12,PA8")
    endif()
    set(RX ${CMAKE_MATCH_2})
    craft_wba_pin(N ${CMAKE_MATCH_1})
    list(APPEND PIN_DEFS CRAFT_TX_PIN=${N})
    craft_wba_pin(N ${RX})
    list(APPEND PIN_DEFS CRAFT_RX_PIN=${N})

    configure_file(${CRAFTCORE_STM32WBA}/link.ld.in ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld @ONLY)
    craft_ram_run(${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    target_sources(${TARGET} PRIVATE
        ${CRAFTCORE_COMMON}/line.c ${CRAFTCORE_COMMON}/id.c ${CRAFTCORE_COMMON}/hal.c
        ${CRAFTCORE_STM32WBA}/src/startup.c ${CRAFTCORE_STM32WBA}/src/stm32wba.c ${CRAFTCORE_STM32WBA}/src/pins.c
        ${CRAFTCORE_STM32WBA}/src/uart.c ${CRAFTCORE_STM32WBA}/src/periph.c)
    target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON} ${CRAFTCORE_STM32WBA}/src)
    target_include_directories(${TARGET} SYSTEM PRIVATE ${cmsis_wba_SOURCE_DIR}/Include ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include)
    target_compile_definitions(${TARGET} PRIVATE
        CRAFT_VERSION="${CF_VERSION}" CRAFT_FW="fw-stm32wba" CRAFT_TARGET="${CRAFT_BOARD}" CRAFT_RADIO=0 CRAFT_UARTS=2
        CRAFT_PINS=128 ${CHIP_DEFINE} CRAFT_CHIP_PINS="pins_${CRAFT_CHIP}.h" ${PIN_DEFS})
    target_compile_options(${TARGET} PRIVATE ${WBA_CPU} -Os -g -ffunction-sections -fdata-sections -std=gnu11 -Wall)
    target_link_options(${TARGET} PRIVATE ${WBA_CPU} -nostartfiles --specs=nano.specs --specs=nosys.specs
        -T${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld -Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,--print-memory-usage
        -Wl,-Map=${TARGET}.map)
    set_target_properties(${TARGET} PROPERTIES CRAFT_CPU "${WBA_CPU}" SUFFIX ".elf" LINK_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    add_custom_command(TARGET ${TARGET} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary ${TARGET}.elf ${TARGET}.bin
        COMMAND ${CMAKE_OBJCOPY} -O ihex ${TARGET}.elf ${TARGET}.hex
        COMMAND ${CMAKE_SIZE} ${TARGET}.elf
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endfunction()
