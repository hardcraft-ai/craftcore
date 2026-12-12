# SPDX-License-Identifier: Apache-2.0
# craftcore for Silicon Labs EFR32 Series 2 boards (EFR32MG22 so far). Configure with fw-stm32/toolchain.cmake (the
# same Arm GCC), include this file after project() and call
#
#     add_executable(mydevice src/main.c ...)
#     craft_firmware(mydevice VERSION 0.1.0)
#
# The chip has no USB: the line protocol runs on a UART, which on a Silicon Labs kit is the serial port of the kit's
# own J-Link (115200 baud). The target gets identity, the WDOG0 watchdog and the LED. A program is installed through
# the debug port: the console's Debug probe section, with the kit's J-Link, writes <target>.bin (at address 0) or
# <target>.hex.
#
#   CRAFT_CHIP    efr32mg22e224f512im40 (the xG22 Explorer Kit's) or another EFR32MG22 part
#   CRAFT_BOARD   the board's name in ++fw and ++id (default: the chip's family, efr32mg22)
#   CRAFT_LED     the LED's pin, e.g. PA4, or PA4- for one that lights when the pin is low; empty for none
#   CRAFT_UART    the UART's TX and RX pins, e.g. PA5,PA6 (the Explorer Kit's serial port through its J-Link)
#
# What the build fetches (not kept in this repository; see NOTICE): Arm's CMSIS core headers and Silicon Labs' device
# headers for the EFR32MG22, each file at a fixed release, checked against its SHA-256.

set(CRAFTCORE_EFR32 ${CMAKE_CURRENT_LIST_DIR})
set(CRAFTCORE_COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
set(CRAFT_CHIP "efr32mg22e224f512im40" CACHE STRING "EFR32MG22 part")
set(CRAFT_BOARD "" CACHE STRING "board name for ++fw and ++id; empty: the chip's family")
set(CRAFT_LED "PA4" CACHE STRING "LED pin (PA4, or PA4- when it lights low); empty for none")
set(CRAFT_UART "PA5,PA6" CACHE STRING "UART TX,RX pins")

if(NOT CRAFT_CHIP MATCHES "^efr32mg22")
    message(FATAL_ERROR "CRAFT_CHIP ${CRAFT_CHIP}: an EFR32MG22 part, e.g. efr32mg22e224f512im40")
endif()
# Flash and RAM from the part number: f512 is 512 kB of flash; every EFR32MG22 has 32 kB of RAM
string(REGEX MATCH "f([0-9]+)" _ ${CRAFT_CHIP})
set(CHIP_FLASH ${CMAKE_MATCH_1}K)
set(CHIP_RAM 32K)
string(TOUPPER ${CRAFT_CHIP} CHIP_DEFINE)
if(NOT CRAFT_BOARD)
    set(CRAFT_BOARD_NAME efr32mg22)
else()
    set(CRAFT_BOARD_NAME ${CRAFT_BOARD})
endif()

include(FetchContent)
FetchContent_Declare(cmsis_core
    URL https://github.com/ARM-software/CMSIS_6/archive/refs/tags/v6.1.0.tar.gz
    URL_HASH SHA256=d8a044e4b50b7112476d6855a12c729ae2b70b3f77a2a038c23890e9a3515973 SOURCE_SUBDIR none)
FetchContent_MakeAvailable(cmsis_core)

# Silicon Labs' device headers: one folder of their SDK, fetched file by file (the SDK itself is large)
set(SILABS_SDK_TAG v2025.6.3)
if(FETCHCONTENT_BASE_DIR)
    set(SILABS_INCLUDE ${FETCHCONTENT_BASE_DIR}/efr32mg22/Include)
else()
    set(SILABS_INCLUDE ${CMAKE_BINARY_DIR}/_deps/efr32mg22/Include)
endif()
set(SILABS_FILES
    efr32mg22_aes.h 6024855ca7db37ada92e35f2720b5cbcc43fdca9e69a1b7acb1f310c28fb67c2
    efr32mg22_buram.h 8aa8470079dbd4e0da474db97a3a6fcc8c52981ab192ea07613f0ee267c54afc
    efr32mg22_burtc.h 9101878b3d2e39071ebdb39eade7721bd1ff5fc8addd6dff8752737867ee2e7a
    efr32mg22_cmu.h 6b29de3f0961ecceb3f44ae62b6e4ffd97d1c60f28fbf40b6b29a676aaaba0a2
    efr32mg22_cryptoacc.h 96bbb9666a7dfa4d98154ddc056f34f265b3a1cf1900037d397c834dce17bbf3
    efr32mg22_dcdc.h 13813ca595e25bbb0d913ddb4c398b8edb5643849f9d1cd41e8ee29afc9dfcbb
    efr32mg22_devinfo.h a5e6dd2b5583ae4db8abd958b7e33b947b3094769fc73f4e26952be64f9b6079
    efr32mg22_dma_descriptor.h 9856da3866873a6018e2819a0956153a178a1318f1749f0a9752dd128bbe14cd
    efr32mg22_dpll.h 366913bd8eb7386cc2040fbfe77a66870ce00e5bc5acfadf197e1b073dc3c11f
    efr32mg22_emu.h 7e617f115ffa86eba94676e3efe8ca8b78f01cc19c37f9d55d517b377576feed
    efr32mg22_eusart.h 7f728b7dbe522c277e6c82264639ea5619ec7c59d2c0b583b9270220747b518e
    efr32mg22_fsrco.h 6c2ee70c9832552bd6834d20ea978a4b6b88c51813852370b5baddedf81939a9
    efr32mg22_gpcrc.h 838eee32ef796533c030076fdb6768711d45778fd466ecd8790c8cfa1466d871
    efr32mg22_gpio.h 919e36f65d312fcda65de75f05bcf7ae7a2d338de3052aca0ca49c62127d828a
    efr32mg22_gpio_port.h a7e85bb8550c34b212cab574e4b4ac9d0331f4c0b23b22dcbb1b7811c83dda13
    efr32mg22_hfrco.h ef8900ecf6d154606e0ce4709f14f7eca9e8ecb9a089f399d0b0b8ce5ad140ad
    efr32mg22_hfxo.h aeccded0ad9b0f0ab79cfa96e29cf0b50959dd7a54d16230765e590b84397dd6
    efr32mg22_i2c.h 6d2db807bd1cc1dadbbd52cff052fd996e703d3f6b59a2382f7723906bf1218f
    efr32mg22_iadc.h 6877bfb0443942fb14fd9c5926e09561e0cebf297003da0d2ed427d89360789f
    efr32mg22_icache.h 857f10764547b2c2a1b14010d3c04ed344f2af1e233d93ffdbe6a023a05901cf
    efr32mg22_ldma.h 833a1b2d612960040628e28580ffefe5d02e73e2267f9823d7c3176d100382b8
    efr32mg22_ldmaxbar.h 7116300a3e62da925a0a2991e71cc3f3fee14ae2aaa0cc768d57d7c82fef6696
    efr32mg22_ldmaxbar_defines.h c4163105ce8f1b076fa7a8209cd305a09b13a4d22dbab9822524cc8d1792f3cf
    efr32mg22_letimer.h d50eb8e8fa87a9ebf38bd42aafea5ad08cbc7c940e9b84143830da3fc232fd98
    efr32mg22_lfrco.h fbf1da91671470d71c02bb0c14c1a57d2098ec4c76193acd1aed2852caf8af0b
    efr32mg22_lfxo.h 7f7b6a56b62c3166bf2cebb57ce90afa67279744cc9cc2cf60c886ab3e6b377d
    efr32mg22_msc.h ee6e2aaac9da153dd701f941c1f712f89855005f4c08e2903b1f3720455b6df0
    efr32mg22_pdm.h c8242e2c77ce3839dc7e64a798eeb0e48444f96680652812ac62f9e4adfee343
    efr32mg22_prs.h 3d084a1ca253115ca825cc68e5b19c74322437be7649015e6a03fbf32e64d9fd
    efr32mg22_prs_signals.h ca636eacbdad8d8b63c1d4c8eef0bac445dd2828f10df72cb7dc3ff223f0df87
    efr32mg22_rtcc.h 7866f2bc6d286a4621be92f9de870c15e602441960f4bdf481050f6fdcd48355
    efr32mg22_smu.h a5fcbd18b871497fe3759502eb95c34bf6b2c43f223d67e91949bca7a49d0746
    efr32mg22_syscfg.h 8e31696e3b63873b6fb412dfa14da216954c4fc1295e6853dfb1a39a8a83d370
    efr32mg22_timer.h 6170f0c055ac17b79a70faa28f6c4192f2599b3a16364148344f67577ccd0ce7
    efr32mg22_ulfrco.h 94553b8d1856ed521b939fb79469b7c2a7f196b1adc22ed46c00ec67a3cc6bcf
    efr32mg22_usart.h 9521a3a7ec9b5e3923197b0831db8605f1ccca393082ddc835e61edc5d7e1229
    efr32mg22_wdog.h 50468ef0ad8f225eb352e630875843ddb26294b8358725963fbabe5fb6e00778
    efr32mg22a224f512im40.h 6c3d5fabd825f57e6aedf215fe830c7b4543e0913ee925286a3f26b7b8359007
    efr32mg22c224f512gn32.h 5f86b6638028694bc2b4d2bc6e4610e77b109f556fbf52a55b920034da9b2507
    efr32mg22c224f512im32.h 352fa71d6dc28984eeea6822160d95fc9dd5599c0c31c039e3f4855fbb4072bc
    efr32mg22c224f512im40.h 1cd237188d84db1f72876f6290e783adaa82940aae80f05f707f6c7f052bf440
    efr32mg22e224f512im32.h d8e82e7327c7eb5b29feadd02257d2e1cff887a7074f3519a53371f7b8e5188b
    efr32mg22e224f512im40.h 63e9a0bcc5d1acf57bcbe6e9bdb9aa81f484951964a15765b577c4508d53cfe6
    em_device.h 47f5b725eff2b3c2be6d23e237bee711b9a30d0259c3ffde04072a47ddf09abe
    system_efr32mg22.h 92a33a30d4ae5a02f817dd1666a98416aba4a3ad6192e2bee1891a60d05135ef
)
list(LENGTH SILABS_FILES N)
math(EXPR LAST "${N} - 1")
foreach(I RANGE 0 ${LAST} 2)
    math(EXPR J "${I} + 1")
    list(GET SILABS_FILES ${I} FILE)
    list(GET SILABS_FILES ${J} HASH)
    if(NOT EXISTS ${SILABS_INCLUDE}/${FILE})
        file(DOWNLOAD
            https://raw.githubusercontent.com/SiliconLabs/simplicity_sdk/${SILABS_SDK_TAG}/platform/Device/SiliconLabs/EFR32MG22/Include/${FILE}
            ${SILABS_INCLUDE}/${FILE} EXPECTED_HASH SHA256=${HASH} STATUS ST)
        list(GET ST 0 CODE)
        if(CODE)
            message(FATAL_ERROR "fetching ${FILE}: ${ST}")
        endif()
    endif()
endforeach()

function(craft_firmware TARGET)
    cmake_parse_arguments(CF "" "VERSION" "" ${ARGN})
    if(NOT CF_VERSION)
        message(FATAL_ERROR "craft_firmware(${TARGET} VERSION x.y.z)")
    endif()

    # Pins: "PA4" -> port number, pin; a trailing "-" for an LED that lights low
    set(PIN_DEFS "")
    if(CRAFT_LED)
        if(NOT CRAFT_LED MATCHES "^P([A-D])([0-9]+)(-?)$")
            message(FATAL_ERROR "CRAFT_LED ${CRAFT_LED}: a pin like PA4, or PA4- when it lights low")
        endif()
        string(FIND "ABCD" ${CMAKE_MATCH_1} PORT_N)
        list(APPEND PIN_DEFS CRAFT_LED_PORT=${PORT_N} CRAFT_LED_PIN=${CMAKE_MATCH_2})
        if(CMAKE_MATCH_3)
            list(APPEND PIN_DEFS CRAFT_LED_LOW=1)
        endif()
    endif()
    if(NOT CRAFT_UART MATCHES "^P([A-D])([0-9]+),P([A-D])([0-9]+)$")
        message(FATAL_ERROR "CRAFT_UART ${CRAFT_UART}: TX and RX pins, like PA5,PA6")
    endif()
    string(FIND "ABCD" ${CMAKE_MATCH_1} TX_PORT)
    string(FIND "ABCD" ${CMAKE_MATCH_3} RX_PORT)
    list(APPEND PIN_DEFS CRAFT_TX_PORT=${TX_PORT} CRAFT_TX_PIN=${CMAKE_MATCH_2} CRAFT_RX_PORT=${RX_PORT} CRAFT_RX_PIN=${CMAKE_MATCH_4})

    configure_file(${CRAFTCORE_EFR32}/link.ld.in ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld @ONLY)
    target_sources(${TARGET} PRIVATE
        ${CRAFTCORE_COMMON}/line.c ${CRAFTCORE_COMMON}/id.c
        ${CRAFTCORE_EFR32}/src/startup.c ${CRAFTCORE_EFR32}/src/efr32.c)
    target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON} ${CRAFTCORE_EFR32}/src ${CRAFTCORE_EFR32}/src/compat
        ${SILABS_INCLUDE} ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include)
    target_compile_definitions(${TARGET} PRIVATE
        CRAFT_VERSION="${CF_VERSION}" CRAFT_FW="fw-efr32" CRAFT_TARGET="${CRAFT_BOARD_NAME}" CRAFT_RADIO=0
        ${CHIP_DEFINE}=1 CRAFT_CHIP_HEADER="${CRAFT_CHIP}.h" ${PIN_DEFS})
    set(CPU -mcpu=cortex-m33 -mthumb -mfloat-abi=soft)
    target_compile_options(${TARGET} PRIVATE ${CPU} -Os -g -ffunction-sections -fdata-sections -std=gnu11 -Wall)
    target_link_options(${TARGET} PRIVATE ${CPU} -nostartfiles --specs=nano.specs --specs=nosys.specs
        -T${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld -Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,--print-memory-usage
        -Wl,-Map=${TARGET}.map)
    set_target_properties(${TARGET} PROPERTIES SUFFIX ".elf" LINK_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    add_custom_command(TARGET ${TARGET} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary ${TARGET}.elf ${TARGET}.bin
        COMMAND ${CMAKE_OBJCOPY} -O ihex ${TARGET}.elf ${TARGET}.hex
        COMMAND ${CMAKE_SIZE} ${TARGET}.elf
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endfunction()
