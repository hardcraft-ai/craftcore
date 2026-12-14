# SPDX-License-Identifier: Apache-2.0
# craftcore for nRF52840 boards with the Adafruit nRF52 UF2 bootloader (Seeed XIAO nRF52840, Adafruit Feather
# nRF52840, and the like). Configure with this folder's toolchain.cmake, include this file after project() and call
#
#     add_executable(mydevice src/main.c ...)
#     craft_firmware(mydevice VERSION 0.1.0)
#
# The target gets the line protocol on USB serial (CDC), identity, the watchdog, and ++uf2: a restart into the
# board's bootloader, whose drive takes the next program as a .uf2 (the console writes it from the browser). The
# program sits after the SoftDevice the bootloader keeps (S140 7.x, up to 0x27000) and does not use it yet. The build
# writes <target>.uf2, <target>.bin (from 0x27000) and <target>.hex.
#
#   CRAFT_BOARD   xiao_nrf52840 (the default), nrf52840 (no LED), or nrf52dk: Nordic's nRF52 DK (PCA10040, an
#                 nRF52832), which has no USB of its own: the line protocol goes on its UART to the serial port of the
#                 board's J-Link, the program from address 0 without a SoftDevice, written through the debug port
#                 (the build writes <target>.bin from 0 and <target>.hex, no .uf2); or nrf5340dk: Nordic's nRF5340
#                 DK (PCA10095), the program on the application core with the line protocol on the chip's own USB
#                 (the nRF5340 USB connector of the board), from address 0, written through the debug port as on the
#                 nRF52 DK. The network core, which has the radio, is left in reset
#   CRAFT_LED     the LED's pin, e.g. P0.26, or P0.26- for one that lights when the pin is low; the board's by default
#
# What the build fetches (not kept in this repository; see NOTICE): Arm's CMSIS core headers, Nordic's nrfx (the
# device headers and start-up code of the nRF52) and TinyUSB, each at a fixed release, checked against its SHA-256.

set(CRAFTCORE_NRF52 ${CMAKE_CURRENT_LIST_DIR})
set(CRAFTCORE_COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
set(CRAFT_BOARD "xiao_nrf52840" CACHE STRING "xiao_nrf52840, nrf52840, nrf52dk or nrf5340dk")
set(CRAFT_LED "" CACHE STRING "LED pin (P0.26, or P0.26- when it lights low); empty: the board's")
option(CRAFT_BLE "Bluetooth LE through the SoftDevice" ON)

# The flash after the SoftDevice up to the room kept for data; RAM above what the SoftDevice will want
set(CHIP_APP 0x27000)
set(CHIP_APP_END 0xED000)
set(CHIP_RAM 0x20006000)
set(CHIP_RAM_END 0x20040000)
set(CHIP nrf52840)
set(CRAFT_UART OFF)
set(CRAFT_UF2 ON)
if(CRAFT_BOARD STREQUAL "nrf5340dk")
    # nRF5340 application core: 1 MB flash, all the program's, and 512 kB RAM but its last 16 kB: 8 kB shared with
    # the network core (src/netcore.h), and the 4 kB where Nordic's SystemInit() copies the FICR for non-secure code
    # to read. LED1 on P0.28 (lights low)
    set(CHIP nrf5340)
    set(CHIP_APP 0)
    set(CHIP_APP_END 0x100000)
    set(CHIP_RAM 0x20000000)
    set(CHIP_RAM_END 0x2007C000)
    set(BOARD_LED "P0.28-")
    set(CRAFT_UF2 OFF)
    set(CRAFT_BLE OFF CACHE BOOL "" FORCE)
elseif(CRAFT_BOARD STREQUAL "nrf52dk")
    # nRF52832: 512 kB flash, all the program's, and the lower 32 kB of its RAM: the early chips of the preview kit
    # (PCA10036) take writes there only, and 32 kB is plenty. LED1 on P0.17 (lights low); UART on P0.06 (TX) and
    # P0.08 (RX), as the DK wires them to its J-Link's serial port
    set(CHIP nrf52832)
    set(CHIP_APP 0)
    set(CHIP_APP_END 0x80000)
    set(CHIP_RAM 0x20000000)
    set(CHIP_RAM_END 0x20008000)
    set(BOARD_LED "P0.17-")
    set(CRAFT_UART ON)
    set(CRAFT_UF2 OFF)
    set(CRAFT_BLE OFF CACHE BOOL "" FORCE)   # no SoftDevice on the board
elseif(CRAFT_BOARD STREQUAL "xiao_nrf52840")
    set(BOARD_LED "P0.26-")             # the red one of its three
elseif(CRAFT_BOARD STREQUAL "nrf52840")
    set(BOARD_LED "")
else()
    message(FATAL_ERROR "CRAFT_BOARD ${CRAFT_BOARD}: xiao_nrf52840, nrf52840, nrf52dk or nrf5340dk")
endif()
if(NOT CRAFT_LED)
    set(CRAFT_LED ${BOARD_LED})
endif()

include(FetchContent)
FetchContent_Declare(cmsis_core
    URL https://github.com/ARM-software/CMSIS_6/archive/refs/tags/v6.1.0.tar.gz
    URL_HASH SHA256=d8a044e4b50b7112476d6855a12c729ae2b70b3f77a2a038c23890e9a3515973 SOURCE_SUBDIR none)
FetchContent_Declare(nrfx
    URL https://github.com/NordicSemiconductor/nrfx/archive/refs/tags/v2.11.0.tar.gz
    URL_HASH SHA256=2f8132db721d8a6d2560cf285c34c3a7a91f68e36d2df9c8734b83e4a6e3b0a5 SOURCE_SUBDIR none)
FetchContent_Declare(tinyusb
    URL https://github.com/hathach/tinyusb/archive/refs/tags/0.18.0.tar.gz
    URL_HASH SHA256=e7fa1bd723213749a0362c79eaccc99e84c8adea8f0a63588c4e4812608b7aa9 SOURCE_SUBDIR none)
# The SoftDevice's programming interface (its headers; the SoftDevice itself is in the board's flash already), from
# the Adafruit nRF52 bootloader's sources, which carry the version this bootloader keeps (S140 7.3.0)
FetchContent_Declare(nrf52_bootloader
    URL https://github.com/adafruit/Adafruit_nRF52_Bootloader/archive/refs/tags/0.11.0.tar.gz
    URL_HASH SHA256=87e2276023f1c4aeedb99495afafe0c58e409b660c6ce1421ac20613199f89d7 SOURCE_SUBDIR none)
# P-256 for LE Secure Connections pairing: the SoftDevice asks the program for the Diffie-Hellman key
FetchContent_Declare(micro_ecc
    URL https://github.com/kmackay/micro-ecc/archive/refs/tags/v1.1.tar.gz
    URL_HASH SHA256=0e39fba553f6ae1870c3033201d3eaa61a59bf4aa3bdbabed7a26e1bb5b7e890 SOURCE_SUBDIR none)
FetchContent_MakeAvailable(cmsis_core nrfx tinyusb nrf52_bootloader micro_ecc)

# The network core's program of an nRF5340: 256 kB flash at 0x01000000 and 64 kB RAM at 0x21000000, a Cortex-M33
# without an FPU
function(craft_netcore APP)
    set(NET ${APP}_net)
    set(NRFX ${nrfx_SOURCE_DIR})
    set(CHIP_APP 0x01000000)
    set(CHIP_APP_END 0x01040000)
    set(CHIP_RAM 0x21000000)
    set(CHIP_RAM_END 0x21010000)
    configure_file(${CRAFTCORE_NRF52}/link.ld.in ${CMAKE_CURRENT_BINARY_DIR}/craft_net_link.ld @ONLY)
    add_executable(${NET} ${CRAFTCORE_NRF52}/net/main.c ${NRFX}/mdk/system_nrf5340_network.c)
    target_include_directories(${NET} PRIVATE ${CRAFTCORE_NRF52}/src ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include
        ${NRFX}/mdk)
    target_compile_definitions(${NET} PRIVATE NRF5340_XXAA_NETWORK)
    set(CPU -mcpu=cortex-m33+nodsp -mthumb -mfloat-abi=soft)
    target_compile_options(${NET} PRIVATE ${CPU} -Os -g -ffunction-sections -fdata-sections -std=gnu11 -Wall)
    target_link_options(${NET} PRIVATE ${CPU} -nostartfiles --specs=nano.specs --specs=nosys.specs
        -T${CMAKE_CURRENT_BINARY_DIR}/craft_net_link.ld -Wl,--gc-sections -Wl,--no-warn-rwx-segments
        -Wl,--print-memory-usage)
    set_target_properties(${NET} PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/craft_net_link.ld)
    add_custom_command(TARGET ${NET} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O ihex ${NET}.elf ${NET}.hex
        COMMAND ${CMAKE_SIZE} ${NET}.elf
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    add_dependencies(${APP} ${NET})
endfunction()

function(craft_firmware TARGET)
    cmake_parse_arguments(CF "" "VERSION" "" ${ARGN})
    if(NOT CF_VERSION)
        message(FATAL_ERROR "craft_firmware(${TARGET} VERSION x.y.z)")
    endif()

    # The LED: "P0.26" or "P0.26-" -> port, pin, active level
    set(LED_DEFS "")
    if(CRAFT_LED)
        if(NOT CRAFT_LED MATCHES "^P([01])\\.([0-9]+)(-?)$")
            message(FATAL_ERROR "CRAFT_LED ${CRAFT_LED}: a pin like P0.26, or P0.26- when it lights low")
        endif()
        set(LED_DEFS CRAFT_LED_PORT=NRF_P${CMAKE_MATCH_1} CRAFT_LED_PIN=${CMAKE_MATCH_2})
        if(CMAKE_MATCH_3)
            list(APPEND LED_DEFS CRAFT_LED_LOW=1)
        endif()
    endif()

    set(TUSB ${tinyusb_SOURCE_DIR}/src)
    set(NRFX ${nrfx_SOURCE_DIR})
    configure_file(${CRAFTCORE_NRF52}/link.ld.in ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld @ONLY)
    target_sources(${TARGET} PRIVATE
        ${CRAFTCORE_COMMON}/line.c ${CRAFTCORE_COMMON}/id.c ${CRAFTCORE_NRF52}/src/nrf52.c)
    set(USB_SRC ${CRAFTCORE_NRF52}/src/usb.c
        ${TUSB}/tusb.c ${TUSB}/common/tusb_fifo.c ${TUSB}/device/usbd.c ${TUSB}/device/usbd_control.c
        ${TUSB}/class/cdc/cdc_device.c ${TUSB}/portable/nordic/nrf5x/dcd_nrf5x.c)
    set(CPU -mcpu=cortex-m4 -mthumb -mfloat-abi=hard -mfpu=fpv4-sp-d16)
    if(CHIP STREQUAL "nrf5340")
        target_sources(${TARGET} PRIVATE ${CRAFTCORE_NRF52}/src/startup_nrf5340.c
            ${NRFX}/mdk/system_nrf5340_application.c ${USB_SRC})
        set(CHIP_DEFS NRF5340_XXAA_APPLICATION CRAFT_UART=0 CFG_TUSB_MCU=OPT_MCU_NRF5X)
        set(CPU -mcpu=cortex-m33 -mthumb -mfloat-abi=hard -mfpu=fpv5-sp-d16)
    elseif(CRAFT_UART)
        target_sources(${TARGET} PRIVATE ${CRAFTCORE_NRF52}/src/startup.c ${CRAFTCORE_NRF52}/src/uart.c
            ${NRFX}/mdk/system_nrf52.c)
        set(CHIP_DEFS NRF52832_XXAA CRAFT_UART=1 CRAFT_UART_TX=6 CRAFT_UART_RX=8)
    else()
        target_sources(${TARGET} PRIVATE ${CRAFTCORE_NRF52}/src/startup.c ${NRFX}/mdk/system_nrf52840.c ${USB_SRC})
        set(CHIP_DEFS NRF52840_XXAA CRAFT_UART=0 CFG_TUSB_MCU=OPT_MCU_NRF5X)
    endif()
    set(BLE_SRC ${CRAFTCORE_NRF52}/src/esb.c)   # without the SoftDevice the radio is free for ShockBurst
    set(BLE_DEFS CRAFT_BLE=0 CRAFT_ESB=1)
    if(CHIP STREQUAL "nrf5340")
        # The radio is the network core's: IEEE 802.15.4 there (net/main.c), as a program of its own written to the
        # chip with this one, <target>_net.hex
        set(BLE_SRC ${CRAFTCORE_NRF52}/src/radio154.c)
        set(BLE_DEFS CRAFT_BLE=0 CRAFT_ESB=0 CRAFT_154=1)
        craft_netcore(${TARGET})
    endif()
    if(CRAFT_BLE)
        set(SD_API ${nrf52_bootloader_SOURCE_DIR}/lib/softdevice/s140_nrf52_7.3.0/s140_nrf52_7.3.0_API/include)
        target_include_directories(${TARGET} PRIVATE ${SD_API} ${SD_API}/nrf52 ${micro_ecc_SOURCE_DIR})
        set(BLE_SRC ${CRAFTCORE_NRF52}/src/ble.c ${CRAFTCORE_NRF52}/src/bonds.c ${micro_ecc_SOURCE_DIR}/uECC.c)
        set_source_files_properties(${micro_ecc_SOURCE_DIR}/uECC.c PROPERTIES COMPILE_OPTIONS "-w")
        set(BLE_DEFS CRAFT_BLE=1 CRAFT_ESB=0 SOFTDEVICE_PRESENT S140 NRF_SD_BLE_API_VERSION=7 uECC_SUPPORTS_secp160r1=0
            uECC_SUPPORTS_secp192r1=0 uECC_SUPPORTS_secp224r1=0 uECC_SUPPORTS_secp256k1=0 uECC_SUPPORT_COMPRESSED_POINT=0)
    endif()
    if(BLE_SRC)
        target_sources(${TARGET} PRIVATE ${BLE_SRC})
    endif()
    target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON} ${CRAFTCORE_NRF52}/src ${TUSB}
        ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include ${NRFX} ${NRFX}/mdk ${NRFX}/hal ${NRFX}/templates
        ${NRFX}/drivers/include ${NRFX}/drivers/src)
    target_compile_definitions(${TARGET} PRIVATE
        CRAFT_VERSION="${CF_VERSION}" CRAFT_FW="fw-nrf52" CRAFT_TARGET="${CRAFT_BOARD}" CRAFT_RADIO=0
        ${CHIP_DEFS} CRAFT_UF2=$<BOOL:${CRAFT_UF2}> CRAFT_APP=${CHIP_APP} CRAFT_RAM=${CHIP_RAM} CRAFT_DATA=${CHIP_APP_END} ${LED_DEFS} ${BLE_DEFS})
    target_compile_options(${TARGET} PRIVATE ${CPU} -Os -g -ffunction-sections -fdata-sections -std=gnu11 -Wall)
    target_link_options(${TARGET} PRIVATE ${CPU} -nostartfiles --specs=nano.specs --specs=nosys.specs
        -T${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld -Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,--print-memory-usage
        -Wl,-Map=${TARGET}.map)
    set_target_properties(${TARGET} PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(UF2_CMD "")                     # a .uf2 for the bootloader's drive, where the board has the bootloader
    if(CRAFT_UF2)
        set(UF2_CMD COMMAND ${Python3_EXECUTABLE} ${CRAFTCORE_NRF52}/tools/uf2.py ${TARGET}.bin ${CHIP_APP} ${TARGET}.uf2)
    endif()
    add_custom_command(TARGET ${TARGET} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary ${TARGET}.elf ${TARGET}.bin
        COMMAND ${CMAKE_OBJCOPY} -O ihex ${TARGET}.elf ${TARGET}.hex
        ${UF2_CMD}
        COMMAND ${CMAKE_SIZE} ${TARGET}.elf
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endfunction()
