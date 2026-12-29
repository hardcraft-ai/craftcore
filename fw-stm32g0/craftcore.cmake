# SPDX-License-Identifier: Apache-2.0
# craftcore for ST's STM32G0 (the NUCLEO-G071RB so far). Configure with fw-stm32g0/toolchain.cmake, include this file
# after project() and call
#
#     add_executable(mydevice src/main.c ...)
#     craft_firmware(mydevice VERSION 0.1.0)
#
# The line protocol runs on a UART, which on this board is the serial port of its own ST-LINK (115200 baud). The target
# gets identity, the watchdog and the LED. A program is installed through the debug port: <target>.bin or <target>.hex.
#
#   CRAFT_BOARD   the board: nucleo_g071rb (the default), or a name of your own
#   CRAFT_LED     the LED's pin, e.g. PA5, or PA5- for one that lights when the pin is low; empty for none
#   CRAFT_BUTTON  the button's pin, e.g. PC13, or PC13- for one that is low when pressed; empty for none
#   CRAFT_LOG     where the log of events is (++log): flash (the last 4 kB of it, the default), ram (the newest 8, over a
#                 restart but not a power cut) or off
#   CRAFT_UART    the UART's TX and RX pins, e.g. PA2,PA3 (any the chip has on one UART)
#
# What the build fetches (not kept in this repository; see NOTICE): Arm's CMSIS core headers and ST's device headers for
# the STM32G0, each at a fixed release, checked against its SHA-256.

set(CRAFTCORE_STM32G0 ${CMAKE_CURRENT_LIST_DIR})
set(CRAFTCORE_COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
set(CRAFT_BOARD "nucleo_g071rb" CACHE STRING "nucleo_g071rb, or a name of your own")
set(CRAFT_CHIP "stm32g071rb" CACHE STRING "stm32g071rb")
set(CRAFT_LED "PA5" CACHE STRING "LED pin (PA5, or PA5- when it lights low); empty for none")
set(CRAFT_BUTTON "PC13-" CACHE STRING "Button pin (PC13, or PC13- when it is low pressed); empty for none")
set(CRAFT_LOG "flash" CACHE STRING "The log of events: flash, ram or off")
set(CRAFT_UART "PA2,PA3" CACHE STRING "UART TX,RX pins")

if(CRAFT_CHIP STREQUAL "stm32g071rb")
    set(CHIP_FLASH_KB 128)
    set(CHIP_RAM 36K)
    set(CHIP_DEFINE STM32G071xx)
else()
    message(FATAL_ERROR "CRAFT_CHIP '${CRAFT_CHIP}': stm32g071rb")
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
set(G0_CPU -mcpu=cortex-m0plus -mthumb)

include(${CMAKE_CURRENT_LIST_DIR}/../common/ramrun.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../common/modules.cmake)
include(FetchContent)
FetchContent_Declare(cmsis_core
    URL https://github.com/ARM-software/CMSIS_6/archive/refs/tags/v6.1.0.tar.gz
    URL_HASH SHA256=d8a044e4b50b7112476d6855a12c729ae2b70b3f77a2a038c23890e9a3515973 SOURCE_SUBDIR none)
FetchContent_Declare(cmsis_g0
    URL https://github.com/STMicroelectronics/cmsis-device-g0/archive/refs/tags/v1.4.5.tar.gz
    URL_HASH SHA256=494164a7f00a3571669df90a48707fe3ec38716647fdecbbad64f18dcea65037 SOURCE_SUBDIR none)
FetchContent_MakeAvailable(cmsis_core cmsis_g0)

function(craft_g0_pin OUT NAME)
    if(NOT NAME MATCHES "^P([A-F])([0-9]+)$")
        message(FATAL_ERROR "${NAME}: a pin like PA5")
    endif()
    set(N ${CMAKE_MATCH_2})
    string(FIND "ABCDEF" ${CMAKE_MATCH_1} PORT)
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
        craft_g0_pin(N ${LED})
        list(APPEND PIN_DEFS CRAFT_LED_PIN=${N})
        if(CRAFT_LED MATCHES "-$")
            list(APPEND PIN_DEFS CRAFT_LED_LOW=1)
        endif()
    endif()
    if(NOT CRAFT_UART MATCHES "^(P[A-F][0-9]+),(P[A-F][0-9]+)$")
        message(FATAL_ERROR "CRAFT_UART '${CRAFT_UART}': TX and RX pins, like PA2,PA3")
    endif()
    set(RX ${CMAKE_MATCH_2})
    craft_g0_pin(N ${CMAKE_MATCH_1})
    list(APPEND PIN_DEFS CRAFT_TX_PIN=${N})
    craft_g0_pin(N ${RX})
    list(APPEND PIN_DEFS CRAFT_RX_PIN=${N})

    configure_file(${CRAFTCORE_STM32G0}/link.ld.in ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld @ONLY)
    craft_ram_run(${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    target_sources(${TARGET} PRIVATE
        ${CRAFTCORE_COMMON}/line.c ${CRAFTCORE_COMMON}/id.c ${CRAFTCORE_COMMON}/hal.c
        ${CRAFTCORE_COMMON}/log.c ${CRAFTCORE_STM32G0}/src/log.c
        ${CRAFTCORE_STM32G0}/src/startup.c ${CRAFTCORE_STM32G0}/src/stm32g0.c ${CRAFTCORE_STM32G0}/src/pins.c
        ${CRAFTCORE_STM32G0}/src/uart.c ${CRAFTCORE_STM32G0}/src/periph.c)
    target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON} ${CRAFTCORE_STM32G0}/src)
    target_include_directories(${TARGET} SYSTEM PRIVATE ${cmsis_g0_SOURCE_DIR}/Include ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include)
    target_compile_definitions(${TARGET} PRIVATE
        CRAFT_VERSION="${CF_VERSION}" CRAFT_FW="fw-stm32g0" CRAFT_TARGET="${CRAFT_BOARD}" CRAFT_RADIO=0 CRAFT_UARTS=3
        CRAFT_PINS=96 ${CHIP_DEFINE} CRAFT_CHIP_PINS="pins_${CRAFT_CHIP}.h" ${PIN_DEFS} ${LOG_DEFS})
    target_compile_options(${TARGET} PRIVATE ${G0_CPU} -Os -g -ffunction-sections -fdata-sections -std=gnu11 -Wall)
    target_link_options(${TARGET} PRIVATE ${G0_CPU} -nostartfiles --specs=nano.specs --specs=nosys.specs
        -T${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld -Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,--print-memory-usage
        -Wl,-Map=${TARGET}.map)
    set_target_properties(${TARGET} PROPERTIES CRAFT_CPU "${G0_CPU}" SUFFIX ".elf" LINK_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    add_custom_command(TARGET ${TARGET} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary ${TARGET}.elf ${TARGET}.bin
        COMMAND ${CMAKE_OBJCOPY} -O ihex ${TARGET}.elf ${TARGET}.hex
        COMMAND ${CMAKE_SIZE} ${TARGET}.elf
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endfunction()
