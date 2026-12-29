# SPDX-License-Identifier: Apache-2.0
# craftcore for ST's STM32H5 (the NUCLEO-H563ZI so far). Configure with fw-stm32h5/toolchain.cmake, include this file
# after project() and call
#
#     add_executable(mydevice src/main.c ...)
#     craft_firmware(mydevice VERSION 0.1.0)
#
# The line protocol runs on a UART, which on this board is the serial port of its own ST-LINK (115200 baud). The target
# gets identity, the watchdog and the LED. A program is installed through the debug port: <target>.bin or <target>.hex.
#
#   CRAFT_BOARD   the board: nucleo_h563zi (the default), or a name of your own; ++id says it (the console's build
#                 with CRAFT_NET is nucleo_h563zi_net)
#   CRAFT_LED     the LED's pin, e.g. PB0, or PB0- for one that lights when the pin is low; empty for none
#   CRAFT_BUTTON  the button's pin, e.g. PC13, or PC13- for one that is low when pressed; empty for none
#   CRAFT_NET     the network on the board's Ethernet (off): ++net, the line protocol on TCP port 5025, NAME.local
#   CRAFT_UART    the UART's TX and RX pins, e.g. PD8,PD9 (any the chip has on one UART)
#
# What the build fetches (not kept in this repository; see NOTICE): Arm's CMSIS core headers and ST's device headers for
# the STM32H5, and with CRAFT_NET lwIP, each at a fixed release, checked against its SHA-256.

set(CRAFTCORE_STM32H5 ${CMAKE_CURRENT_LIST_DIR})
set(CRAFTCORE_COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
set(CRAFT_BOARD "nucleo_h563zi" CACHE STRING "nucleo_h563zi, or a name of your own")
set(CRAFT_CHIP "stm32h563z" CACHE STRING "stm32h563z")
set(CRAFT_LED "PB0" CACHE STRING "LED pin (PB0, or PB0- when it lights low); empty for none")
set(CRAFT_BUTTON "PC13" CACHE STRING "Button pin (PC13, or PC13- when it is low pressed); empty for none")
option(CRAFT_NET "The network on the board's Ethernet (lwIP)" OFF)
set(CRAFT_UART "PD8,PD9" CACHE STRING "UART TX,RX pins")

if(CRAFT_CHIP STREQUAL "stm32h563z")
    set(CHIP_FLASH 2M)
    set(CHIP_RAM 640K)
    set(CHIP_DEFINE STM32H563xx)
else()
    message(FATAL_ERROR "CRAFT_CHIP '${CRAFT_CHIP}': stm32h563z")
endif()
set(H5_CPU -mcpu=cortex-m33 -mthumb -mfpu=fpv5-sp-d16 -mfloat-abi=hard)

include(${CMAKE_CURRENT_LIST_DIR}/../common/ramrun.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../common/modules.cmake)
include(FetchContent)
FetchContent_Declare(cmsis_core
    URL https://github.com/ARM-software/CMSIS_6/archive/refs/tags/v6.1.0.tar.gz
    URL_HASH SHA256=d8a044e4b50b7112476d6855a12c729ae2b70b3f77a2a038c23890e9a3515973 SOURCE_SUBDIR none)
FetchContent_Declare(cmsis_h5
    URL https://github.com/STMicroelectronics/cmsis-device-h5/archive/refs/tags/v1.7.0.tar.gz
    URL_HASH SHA256=f6b1e63f81cec1b118bce43154b07ca057708d0a06ff687423fa552f06d88189 SOURCE_SUBDIR none)
FetchContent_MakeAvailable(cmsis_core cmsis_h5)
if(CRAFT_NET)
    FetchContent_Declare(lwip
        URL https://github.com/lwip-tcpip/lwip/archive/refs/tags/STABLE-2_2_1_RELEASE.tar.gz
        URL_HASH SHA256=ce0b7461c0ad9602c376f0bf07c5eb7253b48c7bf66f011c6bf3e2a96731c539 SOURCE_SUBDIR none)
    FetchContent_MakeAvailable(lwip)
endif()

function(craft_h5_pin OUT NAME)
    if(NOT NAME MATCHES "^P([A-H])([0-9]+)$")
        message(FATAL_ERROR "${NAME}: a pin like PB0")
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
    if(CRAFT_BUTTON)
        string(REGEX REPLACE "-$" "" BUTTON ${CRAFT_BUTTON})
        list(APPEND PIN_DEFS CRAFT_BUTTON="${BUTTON}")
        if(CRAFT_BUTTON MATCHES "-$")
            list(APPEND PIN_DEFS CRAFT_BUTTON_LOW=1)
        endif()
    endif()
    if(CRAFT_LED)
        string(REGEX REPLACE "-$" "" LED ${CRAFT_LED})
        craft_h5_pin(N ${LED})
        list(APPEND PIN_DEFS CRAFT_LED_PIN=${N})
        if(CRAFT_LED MATCHES "-$")
            list(APPEND PIN_DEFS CRAFT_LED_LOW=1)
        endif()
    endif()
    if(NOT CRAFT_UART MATCHES "^(P[A-H][0-9]+),(P[A-H][0-9]+)$")
        message(FATAL_ERROR "CRAFT_UART '${CRAFT_UART}': TX and RX pins, like PD8,PD9")
    endif()
    set(RX ${CMAKE_MATCH_2})
    craft_h5_pin(N ${CMAKE_MATCH_1})
    list(APPEND PIN_DEFS CRAFT_TX_PIN=${N})
    craft_h5_pin(N ${RX})
    list(APPEND PIN_DEFS CRAFT_RX_PIN=${N})

    configure_file(${CRAFTCORE_STM32H5}/link.ld.in ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld @ONLY)
    craft_ram_run(${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    target_sources(${TARGET} PRIVATE
        ${CRAFTCORE_COMMON}/line.c ${CRAFTCORE_COMMON}/id.c ${CRAFTCORE_COMMON}/hal.c
        ${CRAFTCORE_STM32H5}/src/startup.c ${CRAFTCORE_STM32H5}/src/stm32h5.c ${CRAFTCORE_STM32H5}/src/pins.c
        ${CRAFTCORE_STM32H5}/src/uart.c ${CRAFTCORE_STM32H5}/src/periph.c)
    target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON} ${CRAFTCORE_STM32H5}/src)
    target_include_directories(${TARGET} SYSTEM PRIVATE ${cmsis_h5_SOURCE_DIR}/Include ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include)
    target_compile_definitions(${TARGET} PRIVATE
        CRAFT_VERSION="${CF_VERSION}" CRAFT_FW="fw-stm32h5" CRAFT_TARGET="${CRAFT_BOARD}" CRAFT_RADIO=0 CRAFT_UARTS=4
        CRAFT_PINS=128 ${CHIP_DEFINE} CRAFT_CHIP_PINS="pins_${CRAFT_CHIP}.h" ${PIN_DEFS})
    if(CRAFT_NET)
        set(LWIP_DIR ${lwip_SOURCE_DIR})
        include(${LWIP_DIR}/src/Filelists.cmake)
        add_library(${TARGET}_lwip OBJECT ${lwipcore_SRCS} ${lwipcore4_SRCS} ${LWIP_DIR}/src/netif/ethernet.c ${lwipmdns_SRCS})
        target_include_directories(${TARGET}_lwip PRIVATE ${CRAFTCORE_COMMON}/lwip ${LWIP_DIR}/src/include)
        target_compile_options(${TARGET}_lwip PRIVATE ${H5_CPU} -Os -g -ffunction-sections -fdata-sections -std=gnu11)
        target_sources(${TARGET} PRIVATE ${CRAFTCORE_COMMON}/netline.c ${CRAFTCORE_STM32H5}/src/eth.c)
        target_link_libraries(${TARGET} PRIVATE ${TARGET}_lwip)
        target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON}/lwip)
        target_include_directories(${TARGET} SYSTEM PRIVATE ${LWIP_DIR}/src/include)
        target_compile_definitions(${TARGET} PRIVATE CRAFT_NET=1)
    endif()
    target_compile_options(${TARGET} PRIVATE ${H5_CPU} -Os -g -ffunction-sections -fdata-sections -std=gnu11 -Wall)
    target_link_options(${TARGET} PRIVATE ${H5_CPU} -nostartfiles --specs=nano.specs --specs=nosys.specs
        -T${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld -Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,--print-memory-usage
        -Wl,-Map=${TARGET}.map)
    set_target_properties(${TARGET} PROPERTIES CRAFT_CPU "${H5_CPU}" SUFFIX ".elf" LINK_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    add_custom_command(TARGET ${TARGET} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary ${TARGET}.elf ${TARGET}.bin
        COMMAND ${CMAKE_OBJCOPY} -O ihex ${TARGET}.elf ${TARGET}.hex
        COMMAND ${CMAKE_SIZE} ${TARGET}.elf
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endfunction()
