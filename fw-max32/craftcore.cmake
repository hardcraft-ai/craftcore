# SPDX-License-Identifier: Apache-2.0
# craftcore for Analog Devices' MAX32657 (the MAX32657EVKIT so far). Configure with fw-max32/toolchain.cmake, include
# this file after project() and call
#
#     add_executable(mydevice src/main.c ...)
#     craft_firmware(mydevice VERSION 0.1.0)
#
# The chip has no USB: the line protocol runs on its UART, which on the kit is the serial port of its own J-Link
# (115200 baud). The target gets identity, the watchdog and the LED. A program is installed through the debug port:
# the console's Debug probe section, with the kit's J-Link, writes <target>.bin or <target>.hex.
#
#   CRAFT_BOARD   the board's name in ++fw and ++id (default max32657)
#   CRAFT_LED     the LED's pin, e.g. P0.13, or P0.13- for one that lights when the pin is low; empty for none
#   CRAFT_BUTTON  the button's pin, e.g. P0.12, or P0.12- for one that is low when pressed; empty for none
#   CRAFT_UART    the UART's TX and RX pins (the chip has them on P0.9,P0.5)
#   CRAFT_LOG     ON (the default) for the log of events (++log): the newest 64, over a restart but not a power cut
#
# What the build fetches (not kept in this repository; see NOTICE): Arm's CMSIS core headers, and Analog Devices'
# register headers as the Zephyr project keeps them, each file at a fixed commit, checked against its SHA-256.

set(CRAFTCORE_MAX32 ${CMAKE_CURRENT_LIST_DIR})
set(CRAFTCORE_COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
set(CRAFT_BOARD "max32657" CACHE STRING "board name for ++fw and ++id")
set(CRAFT_LED "P0.13" CACHE STRING "LED pin (P0.13, or P0.13- when it lights low); empty for none")
set(CRAFT_BUTTON "P0.12-" CACHE STRING "Button pin (P0.12, or P0.12- when it is low pressed); empty for none")
set(CRAFT_UART "P0.9,P0.5" CACHE STRING "UART TX,RX pins")
option(CRAFT_LOG "The log of events in RAM (++log)" ON)

include(${CMAKE_CURRENT_LIST_DIR}/../common/ramrun.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../common/modules.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../common/fetch.cmake)
include(FetchContent)
FetchContent_Declare(cmsis_core
    URL https://github.com/ARM-software/CMSIS_6/archive/refs/tags/v6.1.0.tar.gz
    URL_HASH SHA256=d8a044e4b50b7112476d6855a12c729ae2b70b3f77a2a038c23890e9a3515973 SOURCE_SUBDIR none)
FetchContent_MakeAvailable(cmsis_core)

# Analog Devices' register headers (Apache-2.0)
set(ADI_COMMIT 15a333d46cea1bb9d34f5f3deba4c255fd652528)
if(FETCHCONTENT_BASE_DIR)
    set(ADI_DIR ${FETCHCONTENT_BASE_DIR}/max32657)
else()
    set(ADI_DIR ${CMAKE_BINARY_DIR}/_deps/max32657)
endif()
set(ADI_FILES
    aes_regs.h 87dca62f7f8e46a837b6eb9ff951f69fef829a95901717a12f91bddacef9d2bd
    aeskeys_regs.h 8abacff86822f1519f742f7c1c3d365d6d29402875661e7b4e1400255cf3050b
    boost_regs.h 66760dca27b8cd14936e4e6a49a874478ac9f25fa8b78951c571ef455235bbc5
    crc_regs.h d7d8e6c08eb30294d95ac863d4cf75fcb6a7d1ebbdf9d3b4d64780c79694d9b5
    dma_regs.h 26f649e7ee0e310d45cdb50a1c3fbe3de484c5b6915ffffbe354873ab6c1b1d1
    fcr_regs.h cd36eda2987b7f177a6ccbfa660bd9d900ef98dcd601dabc5d1a489a1a602418
    flc_regs.h 2c9ed76c2386bc63bda059fd6d4f5bbf1571b3a462845efae0db354df4f22e11
    gcr_regs.h 487574b861face36bdeb1d3235eb9563ea21b708dcab7a35246b552b715f8d3a
    gpio_regs.h 0d7c155389081540dbe193c4fcb38ef029a793b9cdb779244023d3117547aee6
    i3c_regs.h 2e443805a45d12d16cba2c0407ab81075298c2512b3f0fe12bef3bcfc3c639f6
    icc_regs.h 4876443daf0995cd9166ca8b3fde6b565c0ffec36af1f86b66666f50e34821b4
    max32657.h 2e7a89f8bda549963c25db0b3eb3d93de070add07149d13e01f9732865d460fc
    mcr_regs.h c8e6134aecbae9fd9bd3f521eed157ad87dd7669acd2d7e3948054c47c5d2f76
    mpc_regs.h 7df39a9f20ba1988cfa311b013904c2229fb02ca64015b09b00328977706e33a
    nspc_regs.h 46e769319e6898557becc4ee785c2bb4f8c8eca38132b5aded190ecd934665ee
    pwrseq_regs.h 39e8b25f70f4721bf333f515983948fdcba2131be69adb798d7120ca12325b0c
    rstz_regs.h 52d50404424a3dee64553afa7148efeae5f7f5ce61b32954fd0a15ce31997b5e
    rtc_regs.h 5ac0bea2ff75ebb137794229df9ffb0d2653a62d808e4c94ef0d4e362bbfd482
    sir_regs.h 3d5e03e92d98b0b0446b5edf5a745aaa3f8ab1334220016c4cc02fe4f988cb3d
    spc_regs.h ba12450691ce7663527d1e897b9e41ecf99699c943e0536556973ee4fa7a6c00
    spi_regs.h 571e1ff7562ace4abab8fa075ea01b58181bed62370597dabee07a67389c5b6a
    system_max32657.h f801631f5628a4a9e90718ba3c3678c109314de0ed0f9d05afc5a0e7018e5134
    tmr_regs.h cb3732a4a64b0686e64ab8c2a8192dce5ce1ec8621397ebe81e2e2b9ee686959
    trimsir_regs.h 9bc24b76a890a73ed4b7d27bd57845a1ff227dcf7c00e3064636d91216488731
    trng_regs.h 193ea98883a27f0e4a413e204059ee5deaba33d0600421cad92997b05e90931c
    uart_regs.h b6c69b68399176895ad4b12afad833d998de9bdaa1a1f61254a159e6362f1bec
    wdt_regs.h 670ee31c3d49573645ff2fcbddb562e3f86195b9a7290bd800e7523eb5c1a532
    wut_regs.h 6d5a449c27de44274b09a617f283f4e58d8980e7a3f698d263e896b04d85338b
)
list(LENGTH ADI_FILES N)
math(EXPR LAST "${N} - 1")
foreach(I RANGE 0 ${LAST} 2)
    math(EXPR J "${I} + 1")
    list(GET ADI_FILES ${I} FILE)
    list(GET ADI_FILES ${J} HASH)
    if(NOT EXISTS ${ADI_DIR}/${FILE})
        craft_fetch(
            https://raw.githubusercontent.com/zephyrproject-rtos/hal_adi/${ADI_COMMIT}/MAX/Libraries/CMSIS/Device/Maxim/MAX32657/Include/${FILE}
            ${ADI_DIR}/${FILE} ${HASH})
    endif()
endforeach()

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
        if(NOT CRAFT_LED MATCHES "^P0\\.([0-9]+)(-?)$")
            message(FATAL_ERROR "CRAFT_LED ${CRAFT_LED}: a pin like P0.13, or P0.13- when it lights low")
        endif()
        list(APPEND PIN_DEFS CRAFT_LED_PIN=${CMAKE_MATCH_1})
        if(CMAKE_MATCH_2)
            list(APPEND PIN_DEFS CRAFT_LED_LOW=1)
        endif()
    endif()
    if(NOT CRAFT_UART MATCHES "^P0\\.([0-9]+),P0\\.([0-9]+)$")
        message(FATAL_ERROR "CRAFT_UART ${CRAFT_UART}: TX and RX pins, like P0.9,P0.5")
    endif()
    list(APPEND PIN_DEFS CRAFT_TX_PIN=${CMAKE_MATCH_1} CRAFT_RX_PIN=${CMAKE_MATCH_2})

    configure_file(${CRAFTCORE_MAX32}/link.ld ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld COPYONLY)
    craft_ram_run(${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    target_sources(${TARGET} PRIVATE
        ${CRAFTCORE_COMMON}/line.c ${CRAFTCORE_COMMON}/id.c ${CRAFTCORE_COMMON}/hal.c ${CRAFTCORE_COMMON}/log.c
        ${CRAFTCORE_MAX32}/src/startup.c ${CRAFTCORE_MAX32}/src/max32.c ${CRAFTCORE_MAX32}/src/hal.c ${CRAFTCORE_MAX32}/src/periph.c)
    target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON} ${CRAFTCORE_MAX32}/src
        ${ADI_DIR} ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include)
    target_compile_definitions(${TARGET} PRIVATE
        CRAFT_VERSION="${CF_VERSION}" CRAFT_FW="fw-max32" CRAFT_TARGET="${CRAFT_BOARD}" CRAFT_RADIO=0
        CONFIG_TRUSTED_EXECUTION_SECURE=1 CRAFT_LOG=$<BOOL:${CRAFT_LOG}> CRAFT_LOG_ENTRIES=64 ${PIN_DEFS})
    set(CPU -mcpu=cortex-m33 -mthumb -mfpu=fpv5-sp-d16 -mfloat-abi=hard)
    target_compile_options(${TARGET} PRIVATE ${CPU} -Os -g -ffunction-sections -fdata-sections -std=gnu11 -Wall)
    target_link_options(${TARGET} PRIVATE ${CPU} -nostartfiles --specs=nano.specs --specs=nosys.specs
        -T${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld -Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,--print-memory-usage
        -Wl,-Map=${TARGET}.map)
    set_target_properties(${TARGET} PROPERTIES CRAFT_CPU "${CPU}" SUFFIX ".elf" LINK_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    add_custom_command(TARGET ${TARGET} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary ${TARGET}.elf ${TARGET}.bin
        COMMAND ${CMAKE_OBJCOPY} -O ihex ${TARGET}.elf ${TARGET}.hex
        COMMAND ${CMAKE_SIZE} ${TARGET}.elf
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endfunction()
