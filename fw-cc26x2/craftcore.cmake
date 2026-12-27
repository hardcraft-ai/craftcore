# SPDX-License-Identifier: Apache-2.0
# craftcore for Texas Instruments CC26x2 boards (the CC2652R LaunchPad so far). Configure with
# fw-cc26x2/toolchain.cmake, include this file after project() and call
#
#     add_executable(mydevice src/main.c ...)
#     craft_firmware(mydevice VERSION 0.1.0)
#
# The chip has no USB: the line protocol runs on a UART, which on a LaunchPad is the first serial port of its XDS110
# (115200 baud). The target gets identity, the watchdog, the LED and
# ++radio (IEEE 802.15.4). A program is installed through the debug port:
# the console's Debug probe section, with the LaunchPad's XDS110, writes <target>.hex.
#
#   CRAFT_BOARD   the board's name in ++fw and ++id (default cc2652)
#   CRAFT_LED     the LED's pin, e.g. DIO7, or DIO7- for one that lights when the pin is low; empty for none
#   CRAFT_UART    the UART's TX and RX pins, e.g. DIO3,DIO2 (the LaunchPad's serial port through its XDS110)
#   CRAFT_LOG     ON (the default) for the log of events (++log): the newest 64, over a restart but not a power cut
#
# What the build fetches (not kept in this repository; see NOTICE): Arm's CMSIS core headers, and the register names,
# start-up trims and radio patch of TI's driver library, each file at a fixed commit, checked against its SHA-256.

set(CRAFTCORE_CC26X2 ${CMAKE_CURRENT_LIST_DIR})
set(CRAFTCORE_COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
set(CRAFT_BOARD "cc2652" CACHE STRING "board name for ++fw and ++id")
set(CRAFT_LED "DIO7" CACHE STRING "LED pin (DIO7, or DIO7- when it lights low); empty for none")
set(CRAFT_UART "DIO3,DIO2" CACHE STRING "UART TX,RX pins")
option(CRAFT_LOG "The log of events in the sensor controller's RAM (++log)" ON)
set(CHIP_FLASH 352K)
set(CHIP_RAM 80K)

include(${CMAKE_CURRENT_LIST_DIR}/../common/ramrun.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../common/modules.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../common/fetch.cmake)
include(FetchContent)
FetchContent_Declare(cmsis_core
    URL https://github.com/ARM-software/CMSIS_6/archive/refs/tags/v6.1.0.tar.gz
    URL_HASH SHA256=d8a044e4b50b7112476d6855a12c729ae2b70b3f77a2a038c23890e9a3515973 SOURCE_SUBDIR none)
FetchContent_MakeAvailable(cmsis_core)

# TI's driver library (BSD-3-Clause), from the Zephyr project's copy: only the files used here
set(TI_COMMIT ea2fbe6f88d702191df43b2f42f3a6b674bdcb17)
if(FETCHCONTENT_BASE_DIR)
    set(TI_DIR ${FETCHCONTENT_BASE_DIR}/cc13x2_cc26x2)
else()
    set(TI_DIR ${CMAKE_BINARY_DIR}/_deps/cc13x2_cc26x2)
endif()
set(TI_FILES
    driverlib/adi.h d794c4146bdddd822704ac19738f26a12d101ba7cd56791da18de391af65daa4
    driverlib/aon_batmon.h 744566835a89db26e2cebf07e85c5060db1d5b5003964c3dd3d775144c6bf050
    driverlib/aon_ioc.h 2310d8254fcbe99b73ec8ffcf1b6a8608123db1332e353139b94b1aa7033fdb4
    driverlib/aon_rtc.h f797e333351f90edb6a681f52f5451a0eed594221bc1cdbd0214a3994394a047
    driverlib/aux_sysif.c a48ec86925dd76576ac0616f70b9015294c80b8181f1670f3b307b7a4d708528
    driverlib/aux_sysif.h 6d1684b1ac0b2c87536364375436696c330e11c47d9883dc52766a8851bd351e
    driverlib/chipinfo.c 332e0eb89a46f5f8ad9713ee21dc30b45985cddfc8cac454f38bd5f8923ebca7
    driverlib/chipinfo.h c0d495913ac912f20da56c533e0f4f3c0a04d20f1cf43e5bf244e45b85bf0de9
    driverlib/cpu.h 14f4155818b3177f346e6d5f3816e70e57560fcea8b203766a5be4976168d65b
    driverlib/ddi.h 4837334829cfa4f1860ddbd4f08464d13ee2c88e8497d9d52f16f9fb7f14e3e2
    driverlib/debug.h 45f5752d0ec25b0425496ca9e3a00bd37b95af722098a55c86c2baf0365da01a
    driverlib/gpio.h 1649ae0289d4bcc4fd8e5accf7debb904df06a06de0fc3325c3aca90a299409f
    driverlib/interrupt.h dccd631f8da7f799cfa24deb6c8654c1172f42b79416d70efb9b5e8c67c183e2
    driverlib/ioc.h 19cca5533dfd4ab1962b1081f63440704cdf64513ae4c2fca5e171626e9d2c60
    driverlib/osc.h b60654d519b1f7ca37e07fd2912401a60ae107c88dc5e3bc6ec43e7e5c96136d
    driverlib/prcm.h 9e926fee6e57e805836bb9f1dbd1abe15fb49ac70d7fa1c2bf65498595c49f5a
    driverlib/pwr_ctrl.h 251c79cf02223cb2b0925593d1339c6addf1c6c890fcbcca1702197871f71463
    driverlib/rf_common_cmd.h 0ba9c39fd47ff9edffe5d3e28e6ff0bfbb119b3fbd5d7dff6abc1b7eb183218c
    driverlib/rf_data_entry.h 4faf0858c7410181fb8edbab6a507cc122eabad8dff640fa068f52fddbb174a2
    driverlib/rf_ieee_cmd.h 1cc1d5820ef52cf79a7166503f012d9f8af4639152d3e33ec8b24b2305948c50
    driverlib/rf_ieee_mailbox.h 37eefe782e57b9c5436f0b8900680cb82b33abd64489bd2cf022a9f5ac61c35b
    driverlib/rf_mailbox.h b859f3813d614ef1707d041e1d8bd7911850ca45c4dfc6335ee9eded48753e0e
    driverlib/rom.h 03751d19eaeae85a663fbeb95eda2fdaf76ebd228caced56f4664a99e674b214
    driverlib/setup.c dd4f318b7639f2574fd640a11d284d423978d089aec93cd2453862b47b5f17b9
    driverlib/setup.h 5d563ce9f29221af15b7af6afacb1b61f47801703ee724a01799587623af4d80
    driverlib/setup_rom.c 327db16cb9fd97c011129b33fdfb77581889bea28c299df437f276bbc0ffc46c
    driverlib/setup_rom.h 664940f81e3d5d5181e3a5f53ab231a8402b95e2cf877cdfe7d519f28db28571
    driverlib/sys_ctrl.h 3e2d5c68da601c5e086af1df9576dcb7abaddd8615efaff2cd791a407cd63bb2
    driverlib/vims.h f8ceaecd17e370ea1f4bcea2258e50b13bdd9991cbfe4ae591002bf9804fdf7c
    inc/hw_adi.h d2c860c711a05f8dd89b593333d562d63e7f07e41fd34cdc67bf7dd30051b0d0
    inc/hw_adi_2_refsys.h 1646c7219ede2b658065fafa25a45540f5d6faa375c47c1f4f49dd5cd2d0973f
    inc/hw_adi_3_refsys.h daa89742bb4702abf24a0464ad7479277350d8d313578bcdb962462d7c4cce53
    inc/hw_adi_4_aux.h 800cd53162e22d42bc67513ffe202959dec872d39c45284d96535d2c74fb6f4b
    inc/hw_aon_batmon.h dc8c49ebc8cb4e84504d46e0b8305c468f6ae3a8bd93f22cf3fe2d0a05036741
    inc/hw_aon_ioc.h 5c11569f251ecf143efc610cf3c50bead55770a4231fb4a64115c44eff29f305
    inc/hw_aon_pmctl.h d2c1fe1ad66d3042da32e26bc338ea327ceb130a8678eb76c3fbc4d07f96d58c
    inc/hw_aon_rtc.h 0d2c1aff8c3a7f294d1c5042dcb538776f205c602d0f7274b4f9427f910f9207
    inc/hw_aux_smph.h c0c272931a6558cea7987f7e8dce70f2d8928a00ba7a242f0275e84bcd21de92
    inc/hw_aux_sysif.h a82bb617d34e4dd1c3eb1b74432822bc1bac1fb06034c458b6479378cb4eb87b
    inc/hw_ccfg.h 090a35faa8a39849a03eb155cd95ab5bba87d9917742fd9d2e304bbee3b21870
    inc/hw_chip_def.h 615a6ace9d561401e26509a4d50e0bd21a14a07bbae2551e556286edcb6bf64d
    inc/hw_cpu_scs.h 2ea0ee26c16b66f1435d960cb371f775aa73457cd6f7cdd420f27204a3b0ca18
    inc/hw_ddi.h 5519db29c519d35305f98fc247bf2ec1e66620f1b6eb2649b95983721b69bca3
    inc/hw_ddi_0_osc.h eac579a05359dfbd43845c2542c12d5af4b520c371b602fd8847eeea54bb3c43
    inc/hw_fcfg1.h 81ba47c77d11d8816892ea0950d1e2c115c4f00b6fd960c87ca865ffe7ca5c2e
    inc/hw_flash.h 651e937143652471f3cc681c319c429deec58198d9c70c9607aca3c0f7f9c3c7
    inc/hw_gpio.h 3ea9d7dd7c259b9ec8ce361acb41081c925deebcf0a61af8fa19e169dffdbe58
    inc/hw_ints.h 45f8fbd813da981677e178b5b844921bc93b13a13c93bd5a735467050ba29521
    inc/hw_ioc.h 1f7874c44d650ce7ce16ac6e7a5a70eb1292d5b5d2d14a1c3a5498eca57dfd70
    inc/hw_memmap.h 19fe9ac310c59ddd62c254ee92484102a95d610b740da37b60ebb9aeb6daec82
    inc/hw_nvic.h e2bacb2b1b3368be7be0d4a6f01e3f3f0a62c1ce6eadd96a5f4af7a77b8bdb3d
    inc/hw_prcm.h 9ffcfc5a15b30bd5c24cc90e02c6249582ed3bf5573837c20302833f6c8386e0
    inc/hw_rfc_dbell.h c32e065624f1c45d82e1c2937cd4c9b52b303e62b231323a6cb06eaf6393206f
    inc/hw_rfc_pwr.h cb860404e6ade92cbf2bf5ea69a491b9195d62e5f2fcb7f098a39dea6c133eaf
    inc/hw_sysctl.h 0201449a2351281269250d4689db97d949ad191c5568eaee1e9ceccde92fbc7e
    inc/hw_types.h 7be5a36433fd58780a5baa104621b600b02df4e700939b1ceddbb6ee9671cdae
    inc/hw_uart.h 63ad480ac2814e01d680aea7531ed562d7ffbafa8c5f5d696141b85553d3076c
    inc/hw_vims.h 9595121d76c541fa8575e0e4b325517d4749182a8a61409e0c3e719f343b00ac
    inc/hw_wdt.h 88711d06ca76efcc6f5492cf03a861e7838a4855d390ba9394c8a4f79f99004e
    rf_patches/rf_patch_cpe_ieee_802_15_4.c ad2df170b4df9183146f96d2a0d3d9ad3baec599828db9fcb217cea617c0408f
    rf_patches/rf_patch_cpe_ieee_802_15_4.h 85d6d2472f162fc58e0fefacefb9b6adafb512ac1900c73dc7d3441a6e8dbd11
)
list(LENGTH TI_FILES N)
math(EXPR LAST "${N} - 1")
foreach(I RANGE 0 ${LAST} 2)
    math(EXPR J "${I} + 1")
    list(GET TI_FILES ${I} FILE)
    list(GET TI_FILES ${J} HASH)
    if(NOT EXISTS ${TI_DIR}/${FILE})
        craft_fetch(
            https://raw.githubusercontent.com/zephyrproject-rtos/hal_ti/${TI_COMMIT}/simplelink/source/ti/devices/cc13x2_cc26x2/${FILE}
            ${TI_DIR}/${FILE} ${HASH})
    endif()
endforeach()

function(craft_firmware TARGET)
    cmake_parse_arguments(CF "" "VERSION" "" ${ARGN})
    if(NOT CF_VERSION)
        message(FATAL_ERROR "craft_firmware(${TARGET} VERSION x.y.z)")
    endif()

    set(PIN_DEFS "")
    if(CRAFT_LED)
        if(NOT CRAFT_LED MATCHES "^DIO([0-9]+)(-?)$")
            message(FATAL_ERROR "CRAFT_LED ${CRAFT_LED}: a pin like DIO7, or DIO7- when it lights low")
        endif()
        list(APPEND PIN_DEFS CRAFT_LED_PIN=${CMAKE_MATCH_1})
        if(CMAKE_MATCH_2)
            list(APPEND PIN_DEFS CRAFT_LED_LOW=1)
        endif()
    endif()
    if(NOT CRAFT_UART MATCHES "^DIO([0-9]+),DIO([0-9]+)$")
        message(FATAL_ERROR "CRAFT_UART ${CRAFT_UART}: TX and RX pins, like DIO3,DIO2")
    endif()
    list(APPEND PIN_DEFS CRAFT_TX_PIN=${CMAKE_MATCH_1} CRAFT_RX_PIN=${CMAKE_MATCH_2})

    configure_file(${CRAFTCORE_CC26X2}/link.ld.in ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld @ONLY)
    craft_ram_run(${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    target_sources(${TARGET} PRIVATE
        ${CRAFTCORE_COMMON}/line.c ${CRAFTCORE_COMMON}/id.c ${CRAFTCORE_COMMON}/log.c ${CRAFTCORE_COMMON}/ieee154.c
        ${CRAFTCORE_CC26X2}/src/startup.c ${CRAFTCORE_CC26X2}/src/cc26x2.c ${CRAFTCORE_COMMON}/hal.c ${CRAFTCORE_CC26X2}/src/hal.c ${CRAFTCORE_CC26X2}/src/periph.c ${CRAFTCORE_CC26X2}/src/radio154.c
        ${TI_DIR}/rf_patches/rf_patch_cpe_ieee_802_15_4.c
        ${TI_DIR}/driverlib/setup.c ${TI_DIR}/driverlib/setup_rom.c ${TI_DIR}/driverlib/chipinfo.c ${TI_DIR}/driverlib/aux_sysif.c)
    target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON} ${CRAFTCORE_CC26X2}/src
        ${TI_DIR} ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include)
    target_compile_definitions(${TARGET} PRIVATE
        CRAFT_VERSION="${CF_VERSION}" CRAFT_FW="fw-cc26x2" CRAFT_TARGET="${CRAFT_BOARD}" CRAFT_RADIO=0
        CRAFT_LOG=$<BOOL:${CRAFT_LOG}> CRAFT_LOG_ENTRIES=64 ${PIN_DEFS})
    set(CPU -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard)
    target_compile_options(${TARGET} PRIVATE ${CPU} -Os -g -ffunction-sections -fdata-sections -std=gnu11 -Wall)
    target_link_options(${TARGET} PRIVATE ${CPU} -nostartfiles --specs=nano.specs --specs=nosys.specs
        -T${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld -Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,--print-memory-usage
        -Wl,-Map=${TARGET}.map)
    set_target_properties(${TARGET} PROPERTIES CRAFT_CPU "${CPU}" SUFFIX ".elf" LINK_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    add_custom_command(TARGET ${TARGET} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary -R .ccfg ${TARGET}.elf ${TARGET}.bin    # for CRAFT_RAM_RUN: the CCFG stays the flash's own
        COMMAND ${CMAKE_OBJCOPY} -O ihex ${TARGET}.elf ${TARGET}.hex
        COMMAND ${CMAKE_SIZE} ${TARGET}.elf
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endfunction()
