# SPDX-License-Identifier: Apache-2.0
# craftcore for Microchip's SAM E51 and PIC32CM MC (their Curiosity Nano boards so far). Configure with
# fw-sam/toolchain.cmake, include this file after project() and call
#
#     add_executable(mydevice src/main.c ...)
#     craft_firmware(mydevice VERSION 0.1.0)
#
# The line protocol runs on a UART, which on these boards is the serial port of the board's own debugger (115200 baud).
# The target gets identity, the watchdog and the LED. A program is installed through the debug port: <target>.bin or
# <target>.hex.
#
#   CRAFT_BOARD   the board: same51_cnano (the default) or pic32cm_cnano. Another name is a board of your own; say then
#   CRAFT_CHIP    its chip: same51j20a or pic32cm1216mc00032
#   CRAFT_LED     the LED's pin, e.g. PA14, or PA14- for one that lights when the pin is low; empty for none
#   CRAFT_BUTTON  the button's pin, e.g. PA15, or PA15- for one that is low when pressed; empty for none
#   CRAFT_UART    the UART's TX and RX pins, e.g. PB16,PB17 (any the chip has on one SERCOM, TX on its pad 0)
#   CRAFT_LOG     the log of events (++log): off (the default), or ram: the newest 8, over a restart but not a power cut
#
# What the build fetches (not kept in this repository; see NOTICE): Arm's CMSIS core headers, and the chip's register
# headers from Microchip's device pack, each at a fixed release, checked against its SHA-256.

set(CRAFTCORE_SAM ${CMAKE_CURRENT_LIST_DIR})
set(CRAFTCORE_COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
set(CRAFT_BOARD "same51_cnano" CACHE STRING "same51_cnano, pic32cm_cnano, or a name of your own")
if(CRAFT_BOARD STREQUAL "same51_cnano")
    set(BOARD_CHIP same51j20a)
    set(BOARD_LED PA14)
    set(BOARD_BUTTON PA15-)
    set(BOARD_UART PB16,PB17)
elseif(CRAFT_BOARD STREQUAL "pic32cm_cnano")
    set(BOARD_CHIP pic32cm1216mc00032)
    set(BOARD_LED PA23-)
    set(BOARD_BUTTON PA22-)
    set(BOARD_UART PA00,PA01)
endif()
set(CRAFT_CHIP "${BOARD_CHIP}" CACHE STRING "same51j20a or pic32cm1216mc00032")
set(CRAFT_LED "${BOARD_LED}" CACHE STRING "LED pin (PA14, or PA14- when it lights low); empty for none")
set(CRAFT_BUTTON "${BOARD_BUTTON}" CACHE STRING "Button pin (PA15, or PA15- when it is low pressed); empty for none")
set(CRAFT_UART "${BOARD_UART}" CACHE STRING "UART TX,RX pins")
set(CRAFT_LOG "off" CACHE STRING "The log of events: ram or off")
if(CRAFT_LOG STREQUAL "ram")
    set(LOG_DEFS CRAFT_LOG=1)
elseif(CRAFT_LOG STREQUAL "off")
    set(LOG_DEFS "")
else()
    message(FATAL_ERROR "CRAFT_LOG '${CRAFT_LOG}': ram or off")
endif()

if(CRAFT_CHIP STREQUAL "same51j20a")
    set(SAM_CPU -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard)
    set(SAM_DEFINE __SAME51J20A__)
    set(SAM_FLASH 1M)
    set(SAM_RAM 256K)
    set(SAM_PACK Microchip.SAME51_DFP.3.10.289)
    set(SAM_PACK_HASH 5cbe5b5b070ce9c0c09cdc3511ad1288f5cde24e6272f0c235ce01198eb87123)
    set(SAM_INCLUDE include)
elseif(CRAFT_CHIP STREQUAL "pic32cm1216mc00032")
    set(SAM_CPU -mcpu=cortex-m0plus -mthumb -mfloat-abi=soft)
    set(SAM_DEFINE __PIC32CM1216MC00032__)
    set(SAM_FLASH 128K)
    set(SAM_RAM 16K)
    set(SAM_PACK Microchip.PIC32CM-MC_DFP.1.5.244)
    set(SAM_PACK_HASH eb571f953b9653c9a572686482e61ff55c3378e60e038345e7a02bb17e94b127)
    set(SAM_INCLUDE PIC32CM1216MC00032/include)
else()
    message(FATAL_ERROR "CRAFT_CHIP '${CRAFT_CHIP}': same51j20a or pic32cm1216mc00032")
endif()

include(${CMAKE_CURRENT_LIST_DIR}/../common/ramrun.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../common/modules.cmake)
include(FetchContent)
FetchContent_Declare(cmsis_core
    URL https://github.com/ARM-software/CMSIS_6/archive/refs/tags/v6.1.0.tar.gz
    URL_HASH SHA256=d8a044e4b50b7112476d6855a12c729ae2b70b3f77a2a038c23890e9a3515973 SOURCE_SUBDIR none)
FetchContent_Declare(${CRAFT_CHIP}_pack
    URL https://packs.download.microchip.com/${SAM_PACK}.atpack DOWNLOAD_NAME ${CRAFT_CHIP}.zip
    URL_HASH SHA256=${SAM_PACK_HASH} SOURCE_SUBDIR none)
FetchContent_MakeAvailable(cmsis_core ${CRAFT_CHIP}_pack)
set(SAM_INCLUDE ${${CRAFT_CHIP}_pack_SOURCE_DIR}/${SAM_INCLUDE})

function(craft_sam_pin OUT NAME)
    if(NOT NAME MATCHES "^P([AB])([0-9]+)$")
        message(FATAL_ERROR "${NAME}: a pin like PA14")
    endif()
    set(N ${CMAKE_MATCH_2})
    if(CMAKE_MATCH_1 STREQUAL "B")
        math(EXPR N "${N} + 32")
    endif()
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
        craft_sam_pin(N ${LED})
        list(APPEND PIN_DEFS CRAFT_LED_PIN=${N})
        if(CRAFT_LED MATCHES "-$")
            list(APPEND PIN_DEFS CRAFT_LED_LOW=1)
        endif()
    endif()
    if(NOT CRAFT_UART MATCHES "^(P[AB][0-9]+),(P[AB][0-9]+)$")
        message(FATAL_ERROR "CRAFT_UART '${CRAFT_UART}': TX and RX pins, like PB16,PB17")
    endif()
    set(RX ${CMAKE_MATCH_2})
    craft_sam_pin(N ${CMAKE_MATCH_1})
    list(APPEND PIN_DEFS CRAFT_TX_PIN=${N})
    craft_sam_pin(N ${RX})
    list(APPEND PIN_DEFS CRAFT_RX_PIN=${N})

    configure_file(${CRAFTCORE_SAM}/link.ld.in ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld @ONLY)
    craft_ram_run(${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    target_sources(${TARGET} PRIVATE
        ${CRAFTCORE_COMMON}/line.c ${CRAFTCORE_COMMON}/id.c ${CRAFTCORE_COMMON}/hal.c ${CRAFTCORE_COMMON}/log.c
        ${CRAFTCORE_SAM}/src/startup.c ${CRAFTCORE_SAM}/src/sam.c ${CRAFTCORE_SAM}/src/pins.c ${CRAFTCORE_SAM}/src/hal.c
        ${CRAFTCORE_SAM}/src/periph.c)
    target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON} ${CRAFTCORE_SAM}/src)
    target_include_directories(${TARGET} SYSTEM PRIVATE ${SAM_INCLUDE} ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include)
    target_compile_definitions(${TARGET} PRIVATE
        CRAFT_VERSION="${CF_VERSION}" CRAFT_FW="fw-sam" CRAFT_TARGET="${CRAFT_BOARD}" CRAFT_RADIO=0 CRAFT_UARTS=2
        ${SAM_DEFINE} CRAFT_CHIP_HEADER="${CRAFT_CHIP}.h" CRAFT_CHIP_PINS="pins_${CRAFT_CHIP}.h" ${PIN_DEFS} ${LOG_DEFS})
    target_compile_options(${TARGET} PRIVATE ${SAM_CPU} -Os -g -ffunction-sections -fdata-sections -std=gnu11 -Wall)
    target_link_options(${TARGET} PRIVATE ${SAM_CPU} -nostartfiles --specs=nano.specs --specs=nosys.specs
        -T${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld -Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,--print-memory-usage
        -Wl,-Map=${TARGET}.map)
    set_target_properties(${TARGET} PROPERTIES CRAFT_CPU "${SAM_CPU}" SUFFIX ".elf" LINK_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    add_custom_command(TARGET ${TARGET} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary ${TARGET}.elf ${TARGET}.bin
        COMMAND ${CMAKE_OBJCOPY} -O ihex ${TARGET}.elf ${TARGET}.hex
        COMMAND ${CMAKE_SIZE} ${TARGET}.elf
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endfunction()
