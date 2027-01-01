# SPDX-License-Identifier: Apache-2.0
# craftcore for the Raspberry Pi Pico family. Include this file after pico_sdk_init() and call
#
#     add_executable(mydevice-pico src/main.c ...)
#     craft_firmware(mydevice-pico VERSION 0.1.0)
#
# The target gets the line protocol on USB serial, and on a board with a radio also on a TCP socket and Bluetooth LE,
# with identity, Wi-Fi settings and firmware update. On an RP2040 and an RP2350 (Arm) the build also makes the update
# bootloader and packs two files: <target>-full.uf2 (bootloader and application, for the first installation) and <target>.fw (the
# application alone, for updates).

set(CRAFTCORE_FW ${CMAKE_CURRENT_LIST_DIR})
set(CRAFTCORE_COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
include(${CRAFTCORE_COMMON}/modules.cmake)
option(CRAFT_WIFI_POWERSAVE "Wi-Fi power saving (battery builds); off = lowest latency" OFF)
option(CRAFT_LOG "The log of events in flash (++log)" ON)
option(CRAFT_BOOT_TEST "Fault injection in the bootloader and the ++fw commands that drive it (update tests only)" OFF)
set(CRAFT_BOOT_VERSION "1" CACHE STRING "Bootloader version")

function(craft_firmware TARGET)
    cmake_parse_arguments(CF "" "VERSION" "" ${ARGN})
    if(NOT CF_VERSION)
        message(FATAL_ERROR "craft_firmware(${TARGET} VERSION x.y.z)")
    endif()
    # The update bootloader: on the RP2040 and on the RP2350's Arm cores
    if(PICO_PLATFORM STREQUAL "rp2040" OR PICO_PLATFORM STREQUAL "rp2350-arm-s")
        set(BOOTLOADER 1)
    else()
        set(BOOTLOADER 0)
    endif()
    # The board's name in ++id and in an update image, which has room for 15 characters
    set(BOARD ${PICO_BOARD})
    if(PICO_BOARD MATCHES "^pimoroni_tiny2040")
        set(BOARD tiny2040)
    endif()
    if(PICO_CYW43_SUPPORTED)
        set(RADIO 1)
    else()
        set(RADIO 0)
    endif()

    # The line protocol, the commands and the identity are common/ (shared with fw-stm32); the rest is the Pico's
    target_sources(${TARGET} PRIVATE ${CRAFTCORE_COMMON}/line.c ${CRAFTCORE_COMMON}/id.c ${CRAFTCORE_COMMON}/hal.c ${CRAFTCORE_COMMON}/log.c ${CRAFTCORE_COMMON}/delta.c ${CRAFTCORE_FW}/src/log.c ${CRAFTCORE_FW}/src/hal.c ${CRAFTCORE_FW}/src/periph.c ${CRAFTCORE_FW}/src/pico.c ${CRAFTCORE_FW}/src/fw.c)
    target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON} ${CRAFTCORE_FW}/src ${CRAFTCORE_FW}/boot ${CRAFTCORE_FW}/config)
    target_compile_definitions(${TARGET} PRIVATE
        CRAFT_VERSION="${CF_VERSION}"
        CRAFT_FW="fw-pico"
        CRAFT_HAL_WAIT_US=1
        CRAFT_UARTS=2
        CRAFT_STORE=1
        CRAFT_LOG=$<IF:$<BOOL:${CRAFT_LOG}>,2,0>
        CRAFT_LOG_WORD_ELSEWHERE=1
        CRAFT_TARGET="${BOARD}"
        CRAFT_RADIO=${RADIO}
        CRAFT_BOOTLOADER=${BOOTLOADER}
        CRAFT_BOOT_TEST=$<BOOL:${CRAFT_BOOT_TEST}>
        CRAFT_WIFI_POWERSAVE=$<BOOL:${CRAFT_WIFI_POWERSAVE}>
        PICO_STDIO_DEFAULT_CRLF=0
    )
    # How a module for this program is compiled (common/modules.cmake): as the SDK compiles for the chip
    if(PICO_PLATFORM STREQUAL "rp2040")
        set_target_properties(${TARGET} PROPERTIES CRAFT_CPU "-mcpu=cortex-m0plus;-mthumb")
    elseif(PICO_PLATFORM STREQUAL "rp2350-arm-s")
        set_target_properties(${TARGET} PROPERTIES CRAFT_CPU
            "-mcpu=cortex-m33;-mthumb;-march=armv8-m.main+fp+dsp;-mfloat-abi=softfp")
    endif()
    target_link_libraries(${TARGET} pico_stdlib pico_flash pico_unique_id pico_bootrom hardware_watchdog
        hardware_adc hardware_pwm hardware_spi hardware_uart hardware_timer hardware_irq hardware_clocks)
    if(RADIO)
        # The console, served by the device itself at http://NAME.local/ (src/web.c): gzipped into a header
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        set(PAGE ${CMAKE_CURRENT_BINARY_DIR}/craft_page/craft_page.h)
        add_custom_command(OUTPUT ${PAGE}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/craft_page
            COMMAND ${Python3_EXECUTABLE} ${CRAFTCORE_FW}/tools/embed.py ${CRAFTCORE_FW}/../console/index.html ${PAGE} craft_page_gz
            DEPENDS ${CRAFTCORE_FW}/../console/index.html ${CRAFTCORE_FW}/tools/embed.py)
        add_custom_target(${TARGET}-page DEPENDS ${PAGE})
        add_dependencies(${TARGET} ${TARGET}-page)
        target_include_directories(${TARGET} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/craft_page)
        target_sources(${TARGET} PRIVATE ${CRAFTCORE_FW}/src/net.c ${CRAFTCORE_FW}/src/ble.c ${CRAFTCORE_FW}/src/web.c)
        target_link_libraries(${TARGET} pico_cyw43_arch_lwip_poll pico_lwip_mdns pico_btstack_ble pico_btstack_cyw43
            pico_mbedtls pico_rand)
        pico_btstack_make_gatt_header(${TARGET} PRIVATE "${CRAFTCORE_FW}/src/craft_gatt.gatt")
    endif()
    pico_enable_stdio_usb(${TARGET} 1)
    pico_enable_stdio_uart(${TARGET} 0)
    pico_add_extra_outputs(${TARGET})

    if(BOOTLOADER)
        # The application runs behind the update bootloader: it is linked to start at slot A instead of the start of
        # flash, and without the second stage boot code, which the bootloader image carries (an RP2350 has none: its
        # ROM sets the flash up). The linker script is the SDK's own for the chip with those changes, made at configure time.
        target_sources(${TARGET} PRIVATE ${CRAFTCORE_FW}/boot/sha256.c)
        file(READ ${PICO_SDK_PATH}/src/rp2_common/pico_crt0/${PICO_CHIP}/memmap_default.ld APP_LD)
        string(REPLACE "INCLUDE \"pico_flash_region.ld\"" "FLASH(rx) : ORIGIN = 0x10008000, LENGTH = 0xEE000" APP_LD "${APP_LD}")
        string(REGEX REPLACE "\\.boot2 : {[^}]*} > FLASH" "/DISCARD/ : { *(.boot2) }" APP_LD "${APP_LD}")
        string(REGEX REPLACE "ASSERT\\(__boot2_end__[^\"]*\"[^\"]*\"\\)" "" APP_LD "${APP_LD}")
        file(WRITE ${CMAKE_BINARY_DIR}/craft_app.ld "${APP_LD}")
        pico_set_linker_script(${TARGET} ${CMAKE_BINARY_DIR}/craft_app.ld)

        if(NOT TARGET craft-boot)
            add_executable(craft-boot ${CRAFTCORE_FW}/boot/main.c ${CRAFTCORE_FW}/boot/sha256.c)
            target_include_directories(craft-boot PRIVATE ${CRAFTCORE_FW}/boot)
            target_compile_definitions(craft-boot PRIVATE BOOT_TEST=$<BOOL:${CRAFT_BOOT_TEST}>)
            target_compile_options(craft-boot PRIVATE -Wall -Wextra -Os)
            target_link_libraries(craft-boot pico_runtime hardware_flash hardware_watchdog pico_bootrom)
            pico_add_extra_outputs(craft-boot)
        endif()

        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        add_custom_target(${TARGET}-images ALL
            COMMAND ${Python3_EXECUTABLE} ${CRAFTCORE_FW}/tools/fwimage.py
                    --boot craft-boot.bin --app ${TARGET}.bin --version ${CF_VERSION} --boot-version ${CRAFT_BOOT_VERSION}
                    --target ${BOARD} --chip ${PICO_CHIP} --uf2 ${TARGET}-full.uf2 --fw ${TARGET}.fw
            DEPENDS ${TARGET} craft-boot ${CRAFTCORE_FW}/tools/fwimage.py
            WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
    endif()
endfunction()
