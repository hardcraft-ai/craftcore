# SPDX-License-Identifier: Apache-2.0
# craftcore for STM32 boards with USB. Configure with this folder's toolchain.cmake, include this file after
# project() and call
#
#     add_executable(mydevice src/main.c ...)
#     craft_firmware(mydevice VERSION 0.1.0)
#
# The target gets the line protocol on USB serial (CDC), identity, the IWDG watchdog, and ++dfu: a restart into the
# chip's own USB DFU bootloader in ROM, through which the console or dfu-util installs the next program. The build
# writes <target>.bin (for DFU, at the start of flash) and <target>.hex.
#
#   CRAFT_CHIP    stm32f042x6 or stm32f072xb
#   CRAFT_BOARD   the board's name in ++fw and ++id (default: the chip, e.g. stm32f072)
#   CRAFT_LED     the LED's pin, e.g. PA5, or PA5- for one that lights when the pin is low; empty for none
#   CRAFT_LOG     the log of events (++log): off (the default), or ram: the newest 8, over a restart but not a power cut
#
# What the build fetches (not kept in this repository; see NOTICE): Arm's CMSIS core headers, ST's device headers for
# the STM32F0 and TinyUSB, each at a fixed release, checked against its SHA-256. Set FETCHCONTENT_BASE_DIR to keep
# them between builds.

set(CRAFTCORE_STM32 ${CMAKE_CURRENT_LIST_DIR})
set(CRAFTCORE_COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
set(CRAFT_CHIP "stm32f072xb" CACHE STRING "stm32f042x6 or stm32f072xb")
set(CRAFT_BOARD "" CACHE STRING "board name for ++fw and ++id; empty: the chip")
set(CRAFT_LED "" CACHE STRING "LED pin (PA5, or PA5- when it lights low); empty for none")
set(CRAFT_LOG "off" CACHE STRING "The log of events: ram or off")

# chip: flash, RAM, flash page, ST's header define, ROM bootloader address, how DFU is reached
#   jump: the ROM is started from a restart; empty: page 0 is erased and the option bytes reloaded, so that the ROM's
#   own check finds the flash empty and stays (an STM32F042's ROM goes back to the flash when started any other way)
if(CRAFT_CHIP STREQUAL "stm32f042x6")
    set(CHIP_FLASH 32K)
    set(CHIP_RAM 6K)
    set(CHIP_PAGE 1024)
    set(CHIP_DEFINE STM32F042x6)
    set(CHIP_SYSMEM 0x1FFFC400)
    set(CHIP_DFU_EMPTY 1)
elseif(CRAFT_CHIP STREQUAL "stm32f072xb")
    set(CHIP_FLASH 128K)
    set(CHIP_RAM 16K)
    set(CHIP_PAGE 2048)
    set(CHIP_DEFINE STM32F072xB)
    set(CHIP_SYSMEM 0x1FFFC800)
    set(CHIP_DFU_EMPTY 0)
else()
    message(FATAL_ERROR "CRAFT_CHIP ${CRAFT_CHIP}: stm32f042x6 or stm32f072xb")
endif()
if(CRAFT_LOG STREQUAL "ram")
    set(LOG_DEFS CRAFT_LOG=1)
elseif(CRAFT_LOG STREQUAL "off")
    set(LOG_DEFS "")
else()
    message(FATAL_ERROR "CRAFT_LOG '${CRAFT_LOG}': ram or off")
endif()
if(NOT CRAFT_BOARD)
    string(REGEX REPLACE "x.*$" "" CRAFT_BOARD_NAME ${CRAFT_CHIP})
else()
    set(CRAFT_BOARD_NAME ${CRAFT_BOARD})
endif()

include(${CMAKE_CURRENT_LIST_DIR}/../common/modules.cmake)
include(FetchContent)
FetchContent_Declare(cmsis_core
    URL https://github.com/ARM-software/CMSIS_6/archive/refs/tags/v6.1.0.tar.gz
    URL_HASH SHA256=d8a044e4b50b7112476d6855a12c729ae2b70b3f77a2a038c23890e9a3515973 SOURCE_SUBDIR none)
FetchContent_Declare(cmsis_f0
    URL https://github.com/STMicroelectronics/cmsis-device-f0/archive/refs/tags/v2.3.7.tar.gz
    URL_HASH SHA256=ff0cb40c54c083e15f38b2e063380ddb88fdedc7162ee15a7de72b8faaad0c4f SOURCE_SUBDIR none)
FetchContent_Declare(tinyusb
    URL https://github.com/hathach/tinyusb/archive/refs/tags/0.18.0.tar.gz
    URL_HASH SHA256=e7fa1bd723213749a0362c79eaccc99e84c8adea8f0a63588c4e4812608b7aa9 SOURCE_SUBDIR none)
# Sources only: SOURCE_SUBDIR names no folder, so nothing of theirs joins this build's own CMake
FetchContent_MakeAvailable(cmsis_core cmsis_f0 tinyusb)

function(craft_firmware TARGET)
    cmake_parse_arguments(CF "" "VERSION" "" ${ARGN})
    if(NOT CF_VERSION)
        message(FATAL_ERROR "craft_firmware(${TARGET} VERSION x.y.z)")
    endif()

    # The LED: "PA5" or "PA5-" -> port letter, pin, active level
    set(LED_DEFS "")
    if(CRAFT_LED)
        if(NOT CRAFT_LED MATCHES "^P([A-F])([0-9]+)(-?)$")
            message(FATAL_ERROR "CRAFT_LED ${CRAFT_LED}: a pin like PA5, or PA5- when it lights low")
        endif()
        string(FIND "ABCDEF" ${CMAKE_MATCH_1} PORT_N)
        set(LED_DEFS CRAFT_LED_PORT=GPIO${CMAKE_MATCH_1} CRAFT_LED_PORT_N=${PORT_N} CRAFT_LED_PIN=${CMAKE_MATCH_2})
        if(CMAKE_MATCH_3)
            list(APPEND LED_DEFS CRAFT_LED_LOW=1)
        endif()
    endif()

    set(TUSB ${tinyusb_SOURCE_DIR}/src)
    configure_file(${CRAFTCORE_STM32}/link.ld.in ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld @ONLY)
    target_sources(${TARGET} PRIVATE
        ${CRAFTCORE_COMMON}/line.c ${CRAFTCORE_COMMON}/id.c ${CRAFTCORE_COMMON}/log.c
        ${CRAFTCORE_STM32}/src/startup.c ${CRAFTCORE_STM32}/src/stm32.c ${CRAFTCORE_COMMON}/hal.c ${CRAFTCORE_STM32}/src/hal.c ${CRAFTCORE_STM32}/src/periph.c ${CRAFTCORE_STM32}/src/usb.c
        ${TUSB}/tusb.c ${TUSB}/common/tusb_fifo.c ${TUSB}/device/usbd.c ${TUSB}/device/usbd_control.c
        ${TUSB}/class/cdc/cdc_device.c ${TUSB}/portable/st/stm32_fsdev/dcd_stm32_fsdev.c)
    target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON} ${CRAFTCORE_STM32}/src ${TUSB}
        ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include ${cmsis_f0_SOURCE_DIR}/Include)
    target_compile_definitions(${TARGET} PRIVATE
        CRAFT_UARTS=2
        CRAFT_VERSION="${CF_VERSION}" CRAFT_FW="fw-stm32" CRAFT_TARGET="${CRAFT_BOARD_NAME}" CRAFT_RADIO=0
        ${CHIP_DEFINE} CRAFT_SYSMEM=${CHIP_SYSMEM} CRAFT_DFU_EMPTY=${CHIP_DFU_EMPTY} CRAFT_PAGE=${CHIP_PAGE}
        CFG_TUSB_MCU=OPT_MCU_STM32F0 ${LED_DEFS} ${LOG_DEFS})
    set(CPU -mcpu=cortex-m0 -mthumb -mfloat-abi=soft)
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
