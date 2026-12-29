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
#   CRAFT_BUTTON  the button's pin, e.g. PC13, or PC13- for one that is low when pressed; empty for none
#   CRAFT_LOG     where the log of events is (++log): flash (16 kB near its end, the default), ram (the newest 8, over a
#                 restart but not a power cut) or off
#   CRAFT_UART    the UART's TX and RX pins, e.g. PB12,PA8 (any the chip has on one UART)
#   CRAFT_RADIO154  ++radio, IEEE 802.15.4 (Thread, Zigbee), with ST's link layer library, fetched by the build under
#                 ST's licence; off by default
#
# What the build fetches (not kept in this repository; see NOTICE): Arm's CMSIS core headers and ST's device headers for
# the STM32WBA, each at a fixed release, checked against its SHA-256.

set(CRAFTCORE_STM32WBA ${CMAKE_CURRENT_LIST_DIR})
set(CRAFTCORE_COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
set(CRAFT_BOARD "nucleo_wba55cg" CACHE STRING "nucleo_wba55cg, or a name of your own")
set(CRAFT_CHIP "stm32wba55cg" CACHE STRING "stm32wba55cg")
set(CRAFT_LED "PB4-" CACHE STRING "LED pin (PB4, or PB4- when it lights low); empty for none")
set(CRAFT_BUTTON "PC13-" CACHE STRING "Button pin (PC13, or PC13- when it is low pressed); empty for none")
set(CRAFT_LOG "flash" CACHE STRING "The log of events: flash, ram or off")
set(CRAFT_UART "PB12,PA8" CACHE STRING "UART TX,RX pins")

if(CRAFT_CHIP STREQUAL "stm32wba55cg")
    set(CHIP_FLASH_KB 1016)              # of 1024: the last 8 kB page keeps Bluetooth's bonds (ble_glue.c)
    set(CHIP_RAM 128K)
    set(CHIP_DEFINE STM32WBA55xx)
else()
    message(FATAL_ERROR "CRAFT_CHIP '${CRAFT_CHIP}': stm32wba55cg")
endif()
# The log's place is the same with and without Bluetooth, so that it is still there after a change of program
if(CRAFT_LOG STREQUAL "flash")
    math(EXPR CHIP_FLASH_KB "${CHIP_FLASH_KB} - 16")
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
set(WBA_CPU -mcpu=cortex-m33 -mthumb -mfpu=fpv5-sp-d16 -mfloat-abi=hard)

include(${CMAKE_CURRENT_LIST_DIR}/../common/ramrun.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../common/modules.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../common/fetch.cmake)
include(FetchContent)
FetchContent_Declare(cmsis_core
    URL https://github.com/ARM-software/CMSIS_6/archive/refs/tags/v6.1.0.tar.gz
    URL_HASH SHA256=d8a044e4b50b7112476d6855a12c729ae2b70b3f77a2a038c23890e9a3515973 SOURCE_SUBDIR none)
FetchContent_Declare(cmsis_wba
    URL https://github.com/STMicroelectronics/cmsis-device-wba/archive/refs/tags/v1.11.0.tar.gz
    URL_HASH SHA256=52d248f9fb6a33c665d7f0d6a7e4e1d3e3d64eaba10da4ec254faca5ec5710d4 SOURCE_SUBDIR none)
FetchContent_MakeAvailable(cmsis_core cmsis_wba)

# The radio: IEEE 802.15.4 for ++radio (Thread, Zigbee), or Bluetooth LE for the line service, one or the other. Its
# registers are not documented: ST's link layer library drives it, a compiled file with a few ST sources around it,
# and for Bluetooth ST's host stack, another compiled file, all under ST's licence (SLA0044: for ST's chips only). The
# build fetches them, each checked against its SHA-256; they are not part of craftcore. Also the transmit power table
# for the chip, from one of ST's examples.
option(CRAFT_RADIO154 "++radio: IEEE 802.15.4, with ST's link layer library (ST's licence)" OFF)
option(CRAFT_BLE "Bluetooth LE: the line service, with ST's link layer and host stack libraries (ST's licence)" OFF)
if(CRAFT_RADIO154 AND CRAFT_BLE)
    message(FATAL_ERROR "CRAFT_RADIO154 and CRAFT_BLE: one or the other, not both yet")
endif()
if(CRAFT_RADIO154 OR CRAFT_BLE)
    set(ST_LL ${FETCHCONTENT_BASE_DIR}/st-link-layer)
    set(ST_WPAN_COMMIT fbcadc7651628c0999afac2defc420eb270774a1)       # STM32CubeWBA's STM32_WPAN at da8c6fe
    set(ST_CUBE_COMMIT da8c6fe9667bdff57c2adb8bf7a76757846f3cbd)
    set(ST_FILES
    link_layer/ll_cmd_lib/inc/bsp.h
        f9376f3314816fcdca170995611f8a66e643a5996585c7e8044edcb7dc66ad52
    link_layer/ll_cmd_lib/inc/_40nm_reg_files/DWC_ble154combo.h
        d484bbf5d4454957c9956e6314b0b11f562da0d9a3a08e1a93972f5934af1fe8
    link_layer/ll_cmd_lib/inc/common_types.h
        6369b9d864cf85a7e7392ebd829e0c2f9a15865f1977a2f26e8ba920bc571646
    link_layer/ll_cmd_lib/inc/mem_intf.h
        c05daf15698cc22c0fc5e2a6c8e6335eab5775b0588dd64361cff0876f99b0b6
    link_layer/ll_cmd_lib/inc/os_wrapper.h
        71af67ef32b2492307e8cd5f882376f87df900e271e90b7598eeb1364ed3675a
    link_layer/ll_cmd_lib/inc/pta.h
        523874a4f31234cf69434008b761346816ab1ff732beaed78bf998888288152f
    link_layer/ll_cmd_lib/inc/hci.h
        e5e30b196be7ff391c6dc313b88e09b9a4791cc284491f82fd1b5193cac930f5
    link_layer/ll_cmd_lib/inc/ll_intf.h
        dac995c0f95c00340849d8df1770910dbb97d246e8cebbf290366a1d183addde
    link_layer/ll_cmd_lib/inc/ll_intf_cmn.h
        0d67c3352aa4958450400f91dbf08e06db0c9afe0dc5105bb2c7a91f6f59e5cb
    link_layer/ll_cmd_lib/inc/event_manager.h
        790ac53f3fa2fa08561f7005cf04d21c0f37c7b61409abbf58249d87b1a0d6a7
    link_layer/ll_cmd_lib/inc/power_table.h
        edc811ea3c23626ca9e9d8d679c3b74516a6eeca571aa2965d58e18e6d90183b
    link_layer/ll_sys/inc/linklayer_plat.h
        303768bad87daf615824507fb6e973e3d59bfe9058e9db6ddf39abc801cc940a
    link_layer/ll_sys/inc/ll_sys.h
        b6a877f0fa3be1d159d80f1ab522c4bd613d41647fe0dd252c00d770776f85ee
    link_layer/ll_sys/inc/ll_sys_startup.h
        b662edd4ca92fe41e9bb7007cfdec813c11b9be0bd3df32f1c91e8e90a8aa518
    link_layer/ll_sys/src/ll_sys_cs.c
        d3b7972b67e31456bd7fa52ff4e1a0d5074ea7b232322755dbf908253b7b8e55
    link_layer/ll_sys/src/ll_sys_dp_slp.c
        6b20b32a8629a6e1a2ab3c6b7db9976fc6d1063c0d8bbe7fd39b86b1f472c813
    link_layer/ll_sys/src/ll_sys_intf.c
        a37fee2d1d0b26d6b46bde82860edb70fa1a5dfd328018814f7a6d6d3edc2b6e
    link_layer/ll_sys/src/ll_sys_startup.c
        de6ed899310cf3ab6a8729a1a5d031eedfea98325cfa2c83ec07659fca86a345
    )
    if(CRAFT_RADIO154)
        set(ST_CONFIG ieee_15_4_basic)
        set(ST_LIBS ${ST_LL}/link_layer/ll_cmd_lib/lib/LinkLayer_802_15_4_V3_0.a)
        set(ST_POWER_TABLE Projects/NUCLEO-WBA55CG/Applications/Phy_802_15_4/Phy_Cli/STM32_WPAN/Target/power_table.c)
        list(APPEND ST_FILES
        link_layer/ll_cmd_lib/inc/st_802154_ral.h
            8dd54939444c405bdd73f9c6e17595c7a06d42b8a6f9f716191f335cb5922efe
        link_layer/ll_cmd_lib/inc/st_802154_ral_callbacks.h
            c63aa30285e64f008e714433f7440c627e57fdc7801ce0a42c5229b53228b4cf
        link_layer/ll_cmd_lib/config/ieee_15_4_basic/ll_fw_config.h
            1f2040abbae2cb8570865a012b131d00196ad5825c0bb50a1d8d7c55e3697968
        link_layer/ll_cmd_lib/lib/LinkLayer_802_15_4_V3_0.a
            8f389468b33a4e8b6c81e79fef7e4bcbc9003f4278776052a8fb47255962481c
        ${ST_POWER_TABLE}
            b96ccd7d6beba024a000c1ef8aa6784d0ef22c6aedd815184184460af0362a47
        )
        # MAC, MAC_LAYER: the 802.15.4 half of the library, as ST builds it;
        # OPENTHREAD_CONFIG_FILE: without ST's MAC above it
        set(ST_DEFINES MAC MAC_LAYER OPENTHREAD_CONFIG_FILE=\"none\")
    else()
        set(ST_CONFIG ble_basic)
        # ST's examples link the full host stack with the basic link layer
        set(ST_LIBS ${ST_LL}/ble/stack/lib/stm32wba_ble_stack_full.a
            ${ST_LL}/link_layer/ll_cmd_lib/lib/LinkLayer_BLE_Basic_V3_0.a)
        set(ST_POWER_TABLE Projects/NUCLEO-WBA55CG/Applications/BLE/BLE_p2pServer/STM32_WPAN/Target/power_table.c)
        list(APPEND ST_FILES
        link_layer/ll_cmd_lib/config/ble_basic/ll_fw_config.h
            fe0a5ad79b803780a3719186705da3f96acf05a718f88056e654cef4eb695158
        link_layer/ll_cmd_lib/lib/LinkLayer_BLE_Basic_V3_0.a
            1157d236f540aaa046589000d0f934ad25f45ed1eaed575ff95c0b378bf4d263
        ble/stack/lib/stm32wba_ble_stack_full.a
            c11b0184384781ea6d0ad2d84814d8834695cfc78f8a8bcc8d10165ebc3c620f
        ble/stack/include/auto/ble_events.h
            71904ce9ceb9b13577864dc7eb85eccfa8b98471bb417e785608245daa6b7e4c
        ble/stack/include/auto/ble_gap_aci.h
            23159d7eaa59d5e711f43587c1906ce2bf516e929a0074bd7de024f9be39db8f
        ble/stack/include/auto/ble_gatt_aci.h
            dc87114c4383046c043c936847e8ab639c2a57dcb88cfe65898ef3e176c12ff6
        ble/stack/include/auto/ble_gen_aci.h
            ba18f1b17eff9361791c896b9ef53e60c8780375d70ef86d857faa58cca5024a
        ble/stack/include/auto/ble_hal_aci.h
            ac113c6cf53f49a4b78dd7f8553b730df239695ca3cc47c371c6ec376fc7c08f
        ble/stack/include/auto/ble_hci_le.h
            7aa874cdab16d3a6e0a130bb021db3fe112312fe669f24f7fa275aec0203adbc
        ble/stack/include/auto/ble_l2cap_aci.h
            77590ce4a56614fbef4ad626e75b59afe5f41c6e754d9ef0a16e0426d82f674a
        ble/stack/include/auto/ble_raw_api.h
            04d736380b25a0bd5cbd8d09908949254f638d528a0f64e5cad3af6b08ed3923
        ble/stack/include/auto/ble_types.h
            75e9b29e467dfffe4136e6969b4ce5ec42ec58da365aba5f6465d78fd1434ef0
        ble/stack/include/auto/ble_vs_codes.h
            b27ed8f1ac3e240dc7e9799fdaafa83da66dfa6a2441c258ebd2ae81dba38b88
        ble/stack/include/auto/ble_wrap.c
            9ac707892c4d5eb1a53856cd093da731d80a8a2ca8d14e6cb2d2dda566d30696
        ble/stack/include/ble_bufsize.h
            3c9f5f2921040d094894004ca7a40cac6a9a84438c0112f717ad8e63c7e59128
        ble/stack/include/ble_codec.h
            9185a6fe0760955e55775e275cdadbd004104fea5b87a70d3d099566363ef93c
        ble/stack/include/ble_const.h
            e21e38beecf52ed72bf08bf1c98f76ee10c65fde575df46c4f6a7819af0bde82
        ble/stack/include/ble_core.h
            9c4888503085f85849f7e1511d8dd9ca4393c52bb5f7de7266d794a36379a1dc
        ble/stack/include/ble_defs.h
            7d4075a71894e26a1031e75301fc5bb123f17d28e504ca3e929d1c1e8efc6d86
        ble/stack/include/ble_legacy.h
            5957e75c4043674a8ef1ebdc5fb7bae2a437df12c0c09df6b69baf0682301ad4
        ble/stack/include/ble_std.h
            322306a1e46ba05e878869229bf34331a740b7b28f8ac0b2b9de2b997b9d7cc5
        ble/stack/include/bleplat.h
            3d3fe15c3e686dcbef06212388db6b672eed9265fcdd63d619c3dcb19ab818af
        ble/stack/include/blestack.h
            b2d7de259b84ba78f76d0d4106483150fcbd0ac504da4a7785e9edf1e152f046
        ${ST_POWER_TABLE}
            0bd49c2ea6ad92c31964c01af59c8325916e87f344d6bd503e7967066f1dcbb9
        )
        # BLE, BLE_LL: the Bluetooth half of ll_sys and of the link layer's headers, as ST builds its Bluetooth examples
        set(ST_DEFINES BLE BLE_LL)
    endif()
    list(LENGTH ST_FILES N)
    math(EXPR LAST "${N} - 1")
    foreach(I RANGE 0 ${LAST} 2)
        math(EXPR J "${I} + 1")
        list(GET ST_FILES ${I} FILE)
        list(GET ST_FILES ${J} HASH)
        if(FILE MATCHES "^Projects/")
            set(FROM https://raw.githubusercontent.com/STMicroelectronics/STM32CubeWBA/${ST_CUBE_COMMIT}/${FILE})
            set(TO ${ST_LL}/${ST_CONFIG}/power_table.c)
        else()
            set(FROM https://raw.githubusercontent.com/STMicroelectronics/stm32-mw-wpan/${ST_WPAN_COMMIT}/${FILE})
            set(TO ${ST_LL}/${FILE})
        endif()
        if(NOT EXISTS ${TO})
            craft_fetch(${FROM} ${TO} ${HASH})
        endif()
    endforeach()
    # ST's sources, built as ST builds them; their warnings are not ours to mend
    set(L ${ST_LL}/link_layer)
    add_library(st_link_layer STATIC
        ${L}/ll_sys/src/ll_sys_cs.c ${L}/ll_sys/src/ll_sys_dp_slp.c ${L}/ll_sys/src/ll_sys_intf.c
        ${L}/ll_sys/src/ll_sys_startup.c ${ST_LL}/${ST_CONFIG}/power_table.c)
    target_include_directories(st_link_layer SYSTEM PUBLIC ${L}/ll_cmd_lib/inc ${L}/ll_cmd_lib/config/${ST_CONFIG}
        ${L}/ll_sys/inc)
    if(CRAFT_BLE)
        # ble_wrap.c: the stack's commands under the names its headers give them (aci_gap_init() and the rest)
        target_sources(st_link_layer PRIVATE ${ST_LL}/ble/stack/include/auto/ble_wrap.c)
        # its headers take __PACKED_STRUCT from CMSIS, which ST's applications include before them
        set_source_files_properties(${ST_LL}/ble/stack/include/auto/ble_wrap.c
            PROPERTIES COMPILE_OPTIONS "-include;cmsis_compiler.h")
        target_include_directories(st_link_layer SYSTEM PUBLIC ${ST_LL}/ble/stack/include ${ST_LL}/ble/stack/include/auto)
    endif()
    target_include_directories(st_link_layer SYSTEM PRIVATE ${cmsis_wba_SOURCE_DIR}/Include ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include)
    target_compile_definitions(st_link_layer PUBLIC ${ST_DEFINES} PHY_40nm_3_00_a DISABLE_RFTS_EXT_EVNT_HNDLR=1
        PRIVATE ${CHIP_DEFINE})
    target_compile_options(st_link_layer PRIVATE ${WBA_CPU} -Os -g -ffunction-sections -fdata-sections -std=gnu11 -w)
endif()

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
    if(CRAFT_BUTTON)
        string(REGEX REPLACE "-$" "" BUTTON ${CRAFT_BUTTON})
        list(APPEND PIN_DEFS CRAFT_BUTTON="${BUTTON}")
        if(CRAFT_BUTTON MATCHES "-$")
            list(APPEND PIN_DEFS CRAFT_BUTTON_LOW=1)
        endif()
    endif()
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
        ${CRAFTCORE_COMMON}/log.c ${CRAFTCORE_STM32WBA}/src/log.c
        ${CRAFTCORE_STM32WBA}/src/startup.c ${CRAFTCORE_STM32WBA}/src/stm32wba.c ${CRAFTCORE_STM32WBA}/src/pins.c
        ${CRAFTCORE_STM32WBA}/src/uart.c ${CRAFTCORE_STM32WBA}/src/periph.c)
    target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON} ${CRAFTCORE_STM32WBA}/src)
    target_include_directories(${TARGET} SYSTEM PRIVATE ${cmsis_wba_SOURCE_DIR}/Include ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include)
    target_compile_definitions(${TARGET} PRIVATE
        CRAFT_VERSION="${CF_VERSION}" CRAFT_FW="fw-stm32wba" CRAFT_TARGET="${CRAFT_BOARD}" CRAFT_RADIO=0 CRAFT_UARTS=2
        CRAFT_PINS=128 ${CHIP_DEFINE} CRAFT_CHIP_PINS="pins_${CRAFT_CHIP}.h" ${PIN_DEFS} ${LOG_DEFS})
    target_compile_options(${TARGET} PRIVATE ${WBA_CPU} -Os -g -ffunction-sections -fdata-sections -std=gnu11 -Wall)
    if(CRAFT_RADIO154)
        target_sources(${TARGET} PRIVATE ${CRAFTCORE_COMMON}/ieee154.c ${CRAFTCORE_STM32WBA}/src/radio154.c
            ${CRAFTCORE_STM32WBA}/src/ll_glue.c)
        target_compile_definitions(${TARGET} PRIVATE CRAFT_RADIO154=1)
    elseif(CRAFT_BLE)
        target_sources(${TARGET} PRIVATE ${CRAFTCORE_STM32WBA}/src/ble.c ${CRAFTCORE_STM32WBA}/src/ble_glue.c
            ${CRAFTCORE_STM32WBA}/src/ll_glue.c)
        target_compile_definitions(${TARGET} PRIVATE CRAFT_BLE=1)
    endif()
    if(CRAFT_RADIO154 OR CRAFT_BLE)
        # The libraries and ST's sources call into ll_glue.c and back: link them as one group
        target_link_libraries(${TARGET} PRIVATE -Wl,--start-group st_link_layer ${ST_LIBS} -Wl,--end-group)
    endif()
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
