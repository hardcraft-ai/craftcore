# SPDX-License-Identifier: Apache-2.0
# craftcore for Silicon Labs boards: EFR32 Series 2 (EFR32MG22, EFR32MG24) and Series 3 (SiMG301). Configure with fw-stm32/toolchain.cmake (the
# same Arm GCC), include this file after project() and call
#
#     add_executable(mydevice src/main.c ...)
#     craft_firmware(mydevice VERSION 0.1.0)
#
# The chip has no USB: the line protocol runs on a UART, which on a Silicon Labs kit is the serial port of the kit's
# own J-Link (115200 baud). The target gets identity, the WDOG0 watchdog and the LED. A program is installed through
# the debug port: the console's Debug probe section, with the kit's J-Link, writes <target>.bin (at the start of the
# flash: 0 on an EFR32MG22, 0x08000000 on an EFR32MG24, 0x01000000 on a SiMG301) or <target>.hex.
#
#   CRAFT_CHIP    efr32mg22e224f512im40 (the xG22 Explorer Kit's) or another EFR32MG22 part, efr32mg24b220f1536im48 (the xG24
#                 Pro Kit's, with a 20 dBm radio) or another EFR32MG24 part, or simg301m104lil (the SixG301 Explorer Kit's) or another SiMG301 part
#   CRAFT_BOARD   the board's name in ++fw and ++id (default: the chip's family, efr32mg22 or simg301)
#   CRAFT_LED     the LED's pin, e.g. PA4, or PA4- for one that lights when the pin is low; empty for none
#   CRAFT_UART    the UART's TX and RX pins, e.g. PA5,PA6 (the xG22 Explorer Kit's serial port through its J-Link)
#   CRAFT_HIGH    a pin held high from the start, e.g. PB0, which on the xG24 Pro Kit joins the UART to the J-Link
#   CRAFT_RADIO154  ++radio, IEEE 802.15.4 (Thread, Zigbee), with Silicon Labs' radio library; on by default on a SiMG301
#   CRAFT_CODE_IN_RAM  the program is kept in the flash and copied into RAM to run; on by default on a SiMG301
#   CRAFT_LOG     where the log of events is (++log): flash (on a SiMG301 the last 8 kB of the flash for data, on the others
#                 the last 16 kB of the flash) or off; the default is flash, on an EFR32MG22 off (not run there yet).
#                 Not in RAM: a SiMG301's reset pin clears it
#                 The LED and the UART default to the chip's Explorer Kit.
#
# What the build fetches (not kept in this repository; see NOTICE): Arm's CMSIS core headers and Silicon Labs' device
# headers for the chip's family, each file at a fixed release, checked against its SHA-256.

set(CRAFTCORE_EFR32 ${CMAKE_CURRENT_LIST_DIR})
set(CRAFTCORE_COMMON ${CMAKE_CURRENT_LIST_DIR}/../common)
set(CRAFT_CHIP "efr32mg22e224f512im40" CACHE STRING "EFR32MG22, EFR32MG24 or SiMG301 part")
set(CRAFT_BOARD "" CACHE STRING "board name for ++fw and ++id; empty: the chip's family")
if(CRAFT_CHIP MATCHES "^efr32mg22.*f([0-9]+)")
    # Flash from the part number: f512 is 512 kB; every EFR32MG22 has 32 kB of RAM
    set(CRAFT_SERIES3 OFF)
    set(CHIP_FLASH ${CMAKE_MATCH_1}K)
    set(CHIP_FLASH_AT 0x00000000)
    set(CHIP_RAM 32K)
    set(CHIP_FAMILY efr32mg22)
    set(KIT_LED PA4)
    set(KIT_UART PA5,PA6)
elseif(CRAFT_CHIP MATCHES "^efr32mg24.*f([0-9]+)")
    set(CRAFT_SERIES3 OFF)
    set(CHIP_FLASH ${CMAKE_MATCH_1}K)
    set(CHIP_FLASH_AT 0x08000000)
    set(CHIP_RAM 256K)                  # or less, by the part: read from its header below
    set(CHIP_FAMILY efr32mg24)
    if(CRAFT_CHIP MATCHES "b220")       # the xG24 Pro Kit's 20 dBm radio board, BRD4187C; the others as the Explorer Kit, BRD2703A
        set(KIT_LED PB2)
        set(KIT_UART PA8,PA9)
        set(KIT_HIGH PB0)
    else()
        set(KIT_LED PA4)
        set(KIT_UART PA5,PA6)
    endif()
elseif(CRAFT_CHIP MATCHES "^simg301m")
    # The code regions as the kit comes: 32 kB and 1984 kB, one after the other; what is after them is for data
    set(CRAFT_SERIES3 ON)
    set(CHIP_FLASH 2016K)
    set(CHIP_FLASH_AT 0x01000000)
    set(CHIP_RAM 512K)
    set(CHIP_FAMILY simg301)
    set(KIT_LED PD3)
    set(KIT_UART PB2,PB0)
else()
    message(FATAL_ERROR "CRAFT_CHIP ${CRAFT_CHIP}: an EFR32MG22 part, e.g. efr32mg22e224f512im40, an EFR32MG24 part, e.g. efr32mg24b220f1536im48, or a SiMG301 part, e.g. simg301m104lil")
endif()
if(CHIP_FAMILY STREQUAL "efr32mg22")
    set(CRAFT_LOG "off" CACHE STRING "The log of events: flash (not run on this chip yet) or off")
else()
    set(CRAFT_LOG "flash" CACHE STRING "The log of events: flash or off")
endif()
if(CRAFT_LOG STREQUAL "off")
    set(LOG_DEFS "")
elseif(NOT CRAFT_LOG STREQUAL "flash")
    message(FATAL_ERROR "CRAFT_LOG '${CRAFT_LOG}': flash or off")
elseif(CRAFT_SERIES3)
    set(LOG_DEFS CRAFT_LOG=2 CRAFT_LOG_AT=0x0138f000u CRAFT_LOG_WORD_ELSEWHERE=1)  # the flash for data: 1636 kB from 0x011f8000
else()                                  # the last two 8 kB pages of the flash, kept from the program
    string(REPLACE "K" "" CHIP_FLASH_KB ${CHIP_FLASH})
    math(EXPR CHIP_FLASH_KB "${CHIP_FLASH_KB} - 16")
    math(EXPR LOG_AT "${CHIP_FLASH_AT} + ${CHIP_FLASH_KB} * 1024" OUTPUT_FORMAT HEXADECIMAL)
    set(CHIP_FLASH ${CHIP_FLASH_KB}K)
    set(LOG_DEFS CRAFT_LOG=2 CRAFT_LOG_AT=${LOG_AT}u CRAFT_LOG_WORD_ELSEWHERE=1)
endif()
option(CRAFT_CODE_IN_RAM "copy the code into RAM at the start and run it there" ${CRAFT_SERIES3})
if(CRAFT_CODE_IN_RAM)
    set(CODE_IN "> RAM AT > FLASH")
else()
    set(CODE_IN "> FLASH")
endif()
set(CRAFT_LED "${KIT_LED}" CACHE STRING "LED pin (PA4, or PA4- when it lights low); empty for none")
set(CRAFT_UART "${KIT_UART}" CACHE STRING "UART TX,RX pins")
set(CRAFT_HIGH "${KIT_HIGH}" CACHE STRING "a pin held high from the start, for what the board switches with it; empty for none")
string(TOUPPER ${CRAFT_CHIP} CHIP_DEFINE)
string(TOUPPER ${CHIP_FAMILY} SILABS_FOLDER)
if(NOT CRAFT_BOARD)
    set(CRAFT_BOARD_NAME ${CHIP_FAMILY})
else()
    set(CRAFT_BOARD_NAME ${CRAFT_BOARD})
endif()

include(${CMAKE_CURRENT_LIST_DIR}/../common/ramrun.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../common/fetch.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../common/modules.cmake)
include(FetchContent)
FetchContent_Declare(cmsis_core
    URL https://github.com/ARM-software/CMSIS_6/archive/refs/tags/v6.1.0.tar.gz
    URL_HASH SHA256=d8a044e4b50b7112476d6855a12c729ae2b70b3f77a2a038c23890e9a3515973 SOURCE_SUBDIR none)
FetchContent_MakeAvailable(cmsis_core)

# Silicon Labs' device headers: one folder of their SDK, fetched file by file (the SDK itself is large)
set(SILABS_SDK_TAG v2025.6.3)
if(FETCHCONTENT_BASE_DIR)
    set(SILABS_INCLUDE ${FETCHCONTENT_BASE_DIR}/${CHIP_FAMILY}/Include)
else()
    set(SILABS_INCLUDE ${CMAKE_BINARY_DIR}/_deps/${CHIP_FAMILY}/Include)
endif()
if(CRAFT_SERIES3)
set(SILABS_FILES
    em_device.h 15a30914f22d694159234e47157ed7140d280f87f2a13b9b87913e5f89c307e3
    simg301_acmp.h 381e518e7d0c53587dc9b0e6fb29f886d05ba331ba1cf2d1a947a1d9068d3115
    simg301_adc.h 6894537ef450316bf7d89420dd654cc45efdf8601c99d9b2fb21cfc9e7ec131e
    simg301_buram.h 68de77b5c116d46008865a7cffb88347000e07b9c1afe3bb98f22f5ae0eb7765
    simg301_burtc.h c6836a56c0f96fcb1d1643ad3b341ebcbf621cd4111c211a43c67638454da68b
    simg301_cmu.h c076db9fd61a5796fb6bc22d7f1a7f6a6954ba3fbd6f4261244cbbb3627fc538
    simg301_devinfo.h 29b05dc87a2d95c6fb0ca88949f6dc532731df6ab210604079629f70eb2d6968
    simg301_devinfo_defines.h 0ad53f0ebf7ef7c6b582c46a866df2f27bb735d404ed38f6fa5d3333691b12cb
    simg301_dma_descriptor.h 2d419402313043e8f3fed2bdaaddffbb284a90cc57ab5d726c31751dcc57c2cf
    simg301_dpll.h 0e972426197eb81c102acbf62fe242b348695d33705785c3a36d6a831d0d0584
    simg301_emu.h 366993e3765fc3fb2feb9d7afc5d560b29e37eea7545718628ea1c82e0c4938a
    simg301_etampdet.h 38b57fc1b3128c95e66a02a2a1de1fff4bdcb1d561406cc0eb90b6f9dda221ec
    simg301_eusart.h ba9d6a979e44124ae54e0f8189fccb5abe9cc65d884e9409257059b803f514b2
    simg301_fsrco.h c54227642a7e1035a2e9c624eb3be6e2be653337e9b42171f67f5ad1b62bc6e6
    simg301_gpcrc.h c54d0223cc7211d7b650e2839b1b356d43ab76e69d3fb48941786c46d18da626
    simg301_gpio.h e1c421b58e856ae0bf870c3b997647456812b298e80b4fe91eb682e38b86f577
    simg301_gpio_port.h b6ee32df0917b37e52c34e97619184df0d7bfa5485f63e9cc07d9233cd0a835c
    simg301_hfrco.h 9aa8e2dee31f10eee2b41d563f0560144f1dc117cf9579b8dd90e9a6f9b8b4d5
    simg301_hfxo.h ee2e12dd199bd50868bc9d0e615a4502c69bf2b897d73ba9b2ba1920bd5897e6
    simg301_hostportal.h fa28fbb793073f45fb5c00eed2fe756b0080750973211bc22c0d813b4a362611
    simg301_hydraram.h 5a51998907d87ff9542839e4bc8b5d62b54c101b2d5cd20a36f50306c5794b96
    simg301_i2c.h 4e4aabdee2308f3081a81292c9f6267f885bdff858a10592646d0e5011aedce0
    simg301_icache.h 458fd8eaf35bdaf8be8557a3304935455bf847553c7eb07997a1d9f9d3f9eed6
    simg301_ksu.h 118322477837ab512be370c6fa654ea96c4a72cd1f482d472253da41355dfe49
    simg301_l2cache.h 6ffea1c4fa0a6a2850b0ed338a3841ca4f6506536484644aee45e243f80804ac
    simg301_ldma.h 2c7184eb1acc335665f1e464a58dfcebe33f31126633e7cd634eac5e6d7e6cb6
    simg301_ldmaxbar.h 24080896d056ecb5474d8038d3b34cd1b55f19d508408e5b6e54502a1c56ebd3
    simg301_ldmaxbar_defines.h d29fb0602006a060b8ee8255cede54be4e844a6dc4e08cd876583e2dd0a3e4e3
    simg301_leddrv.h 330117df42ecdca692368c6ea113611651db7dbfc74e41e0b5b06ad0bd0a0f91
    simg301_letimer.h dd72d68646cf12009a651c3ed06b7cdef7db617c7cbd0592cbdf14e291e184b0
    simg301_lfrco.h f7f4d4472be7b8819abbb79affd245972d9591034c0e9ae49a85b82a544ba188
    simg301_lfxo.h 440160fb522a27b24671b8e5e530ab42ac539a959f51ee64a692b70f5c1d2fcb
    simg301_lpw0portal.h d9e4f20ab507226a67995b2e863fee1ea5fe0d65316d7235794e491d466f7735
    simg301_pcnt.h e78b2f2be3916466c671004a6c9e9c8906fb16a481f6403dabf47545d6ed2ddb
    simg301_pixelrz.h 4558b1cd1411b444f1059aae04a65dfdca4fb9a0fd4a521dc873c29566dbd4f1
    simg301_prs.h 639070628cf3a96c44e8457b542567111a49ea0652d787932862b8e52b07c663
    simg301_prs_signals.h dd080b42929922dbcca1555c4995a7deb287a4b447ace772b8f500739cc95c36
    simg301_rpa.h 21b57e3d28bb4f7a83032e8066063cfb7dac0bc42a424777bac523adff256f5c
    simg301_scratchpad.h dc07f015984d56d8df34adf4a0c26739e31990361b0f32b38f76397793166d0d
    simg301_semailbox.h 860ca0a0bb0ecd11b7c2050774a665514eb2520c919026a39342f0af0f848ce5
    simg301_semaphore.h c158805506eebaf4a02acaee1e0e40889b97b149428a5691f68f6e53a657f2c0
    simg301_seportal.h 078b86a1650d69dde3563703a693440d062f1f35e0121ec35fc7058eaf21a50a
    simg301_smu.h 4ccdd2013e3e360a17f58671768787f7ca1829646fc8e01c29558535574c4145
    simg301_socpll.h d1af7843ff793080762fbe528cab8e67667a47d9790b1e1ff1fdd9791b34ce5f
    simg301_symcrypto.h 452587850c31284975e026ec6022584c54f9b1795806258e8271e36f117e117d
    simg301_syscfg.h 680b92adfc7cc0151374f6ba3837262001938c0b42dde82dbd544932787f647b
    simg301_sysrtc.h 0793fd2e7d00528fb0abc96f66a170200ea771d0c164a6da3ebf5f4f297a3881
    simg301_timer.h 8f97e30634d99ecf90a013f7c0a6321948f39f373d0b3fca4eb4f27da106300d
    simg301_ulfrco.h ead2df224f16f71d1afe975625eb94939a9c123bed638af282f1747bdf5b26d1
    simg301_wdog.h 537de6ea2ae8264a9a0ee0f584b40b4a214155e445b07e23723f8268342630e9
    simg301m103lih.h d98fbbd01026055fe36b385164a5bbf0d54552f1f73fe0cc606fa9f01e332e52
    simg301m104lgh.h 1d7b9705b521b8ff55e69145ec9348c28827da9741e77442d1f4d48509c02960
    simg301m104lgl.h bd4b7213d1dc32471ec893ce14fc65e0504a7c26e75369f802bdf652e3533a07
    simg301m104lih.h c819f545f579a9a0ddf4d22bd75c93ea022f9453fffa771829599ea4f819f73e
    simg301m104lil.h 91b7db171fba0c5d7954051ee8d8f0060dc0e195de827a8f55847b453340a383
    simg301m104xil.h 46ff54728bf8fe79acdd9c5d3eae2c9fa7ea0ba76d6bd79848d77a5cd18c49e2
    simg301m113wih.h 845554cea66abf3b47b8514bfd4ee66c5dc1cdce726aa8933fb7f87e5a18025e
    simg301m114kgh.h 48824024a7ed82a2b755835663b339cdbc0c3dc84c9696665fa22236be680bb8
    simg301m114kih.h d25e4fc8b64d984cfbc502a88ef7c128610e448db4dd8d1992b87d3f78ff36f8
    simg301m114lgh.h 03a08e304a47ec2c75f63acd6fcb9b3959324da0bb41390dc482d266b9425e6a
    simg301m114lih.h 31c0e024b398f6938e0aa8e0a82d6552abdd7d173c56834be5255a34de57db2c
    system_simg301.h 8196048099a771f65bf0c6afe8822d6f044e99135d26bdfa5c877e0e338ec869
)
elseif(CHIP_FAMILY STREQUAL "efr32mg24")
set(SILABS_FILES
    efr32mg24_acmp.h 958b55f1973db5bc2cf922f3e5e55cb98da427921882280128d0c256e4eab5c7
    efr32mg24_aes.h 8ea553735482959d35e0f71c69c37d17db2b81ce88006a3c647c80066d77f49f
    efr32mg24_buram.h a2ab3ad54b6d276fc01d7dde082af0c23762c807aaa3b502da7907b8035c4552
    efr32mg24_burtc.h 295477f5bbd89620f7b0d47833c828c43ca4a6d86475589acb7e46c076f8bd10
    efr32mg24_cmu.h 5b583c6c3459f718e013ec55822caa1c6067d5fbd16490749de849ab854a6f65
    efr32mg24_dcdc.h db14c56610c30604643f821830fe40ab7e9aed4d0b06c911b2e96d8d65490f83
    efr32mg24_devinfo.h 4dad936c7a7a8fea98e300324af0b4b0f57d5839ad1d0615ec75e03f59d452f2
    efr32mg24_dma_descriptor.h 88e6814cb1130b9dd5cad8f3d1168d39de93fcdc8c3e78333fd18391e69a3f97
    efr32mg24_dpll.h 58b5b80d02d5c7fa65f66f2429c7092d13d67f20ff37c99e47d098f5c9c5d0e6
    efr32mg24_emu.h 63c3eefc0a8765782570b5d803d482bfbade4cae80aea69f52da4f5e6f0afbe4
    efr32mg24_eusart.h 39fcdb5fc86b39347cf8a22c67d0c30953c72f7767fcac27e368ce8b0fd4e035
    efr32mg24_fsrco.h 7f0f8a62a3a02443bb4321d6bc8de020425d0cddb3fbbd383a078a86424b0096
    efr32mg24_gpcrc.h 39f0359e864971d92255628a447f690215770fa909953445bf1c68d588382f1f
    efr32mg24_gpio.h f50f9ac4d629d47721de1964a4bb5b2cb233a6409bbb564cc70fad8be0e36000
    efr32mg24_gpio_port.h c6c46b0febdf4153f75b78bde67b503deecfb1c9885f5210d83936f379ade21b
    efr32mg24_hfrco.h 46382f9d68af7af762d5a1258509b753cae131fa7115b2ee2492571311c77fa3
    efr32mg24_hfxo.h be7ab2d0f2aac162f7db9a9c769c1996a5799ec23f277bf89ba560ae7e65c952
    efr32mg24_i2c.h 56e6d165487bdeb6a935dc2d21a44b744aac60bc175a3e12da0e8a95357eb956
    efr32mg24_iadc.h e5ddfe6bdb32d91e3ece3b5c7307632cffb44cc396f85ef7506b773faeea8362
    efr32mg24_icache.h 8400ff6c28be5963945be2a664464303cccce7e31badbb8723e78b339553681c
    efr32mg24_keyscan.h 21dc7d0cbf9efaa252b4f3634696ebccd532a83309a1268021b4fa8a3c3fcf41
    efr32mg24_ldma.h 6ee7bb2700f909b1672348592bf8f72762feda5c02e0db09356418977444d8ba
    efr32mg24_ldmaxbar.h 1095e611cc999d3d038f17e554be4e662ffc4a36543bc421aa3f2fe541e673d1
    efr32mg24_ldmaxbar_defines.h 22bbd4cfe7a06a58bac18d2418cfe5e0ac0fa06451984a84b733f97027c9cb22
    efr32mg24_letimer.h 95f27e9afa62f664c79892d192073d0e14efdfc7ffa5b6535bffab774d6bb93c
    efr32mg24_lfrco.h 641c2ae61d3a3f9e66a6a52f81201aeb10bccf04ac80c5165248a8c5a265745d
    efr32mg24_lfxo.h 0fef90e0e0ef30b0dfd6ed1d9752b2ffccfc0dbc3ffba1d26c2e7284e7dad637
    efr32mg24_mailbox.h 9bf077b1b4d3af7c8da889f26154eeb6897a709bc6aadd6cbc898d5ef3da77b4
    efr32mg24_mpahbram.h 5d8d1b8d9d2a543f804d21f8891a1b839c3204bb812164b8011d7de177496c4f
    efr32mg24_msc.h 7ced59b45529a79d61bf0077fb44d12fb2f5a13749ec7492993408cf7f3fb9eb
    efr32mg24_mvp.h 8436ee9a4b6ebcff78035f7098dd05e5b95817299b122b242917700542d8b593
    efr32mg24_pcnt.h 33df3d5699c084ef76798f35d08402bb988b6c9442e8cfbf5669317dfbb04e97
    efr32mg24_prs.h f8755f82efa0d4c359c457a041096399c4fbc2fd4cab214b3e3fec28bfe68a94
    efr32mg24_prs_signals.h f8752639ef60833012be2907fb341d682dbc4487b3f79bb157ef389d917bbec6
    efr32mg24_scratchpad.h 8e061b1beaaf1d8dd98776cd6f27b947564561c599ab50c892dfd11217e8efed
    efr32mg24_semailbox.h d25ade1cc14ecc5c3dd64520d4a6dfe89e4f8f99d7ce29f760165488d56808c9
    efr32mg24_smu.h a65386f44c3fd50b134944aed3f5e18c06698ce374bc9e9ec856c4890e8c3b6a
    efr32mg24_syscfg.h 7e9b46528b59e0c3d7c333520e6601d4ab2b197527097abc3263778e4883a033
    efr32mg24_sysrtc.h dfee2a6dd9cbcd3fbfa0fe47c163a38fdf397b133c5a750b0bae0da01bf5df1f
    efr32mg24_timer.h 684ebc294f826ce17a1a295b6946b0ffa113111f27aa8d1a5c4feba4fba9331e
    efr32mg24_ulfrco.h 294c010efa293271191f630f04390ac6243099f85abf027f326ef214bd9f2a95
    efr32mg24_usart.h 6df697c51b8f97c42a6c536d660e71a8a63822f46e73537c529b29fee591e0ed
    efr32mg24_vdac.h 9689251891a31e22ac12b3ae3eaa3514fb6676c5a6a5434852d8f73cb54c14e1
    efr32mg24_wdog.h 5dc0690f0536c89be6b06f364d73016edbeb8192f434ff34e4073f63169fe64a
    efr32mg24a010f1024im40.h d542008112d3c172934906248d4350ac1cc11aa70244dabdf4404bb2a7399d95
    efr32mg24a010f1024im48.h bd5f39449b4e58631d995f421c78991e22a864e2a45ddc838664a1c5e72b2e33
    efr32mg24a010f1536gm40.h 0a276c1167d5d951eed5ef06a4f464afedc3f8894af061203f5e4c40be268896
    efr32mg24a010f1536gm48.h 6c7b88aa694717e58b1f87b9d54f39f540affc4e00702eb149a290e16f2b7c44
    efr32mg24a010f1536im40.h 5a0dc8b94ad9d165731d0f8a992602060efe011a6780656ad05716e0bda2cd3b
    efr32mg24a010f1536im48.h 17c9abb4a5ce434ab76f0bad22b23f347edfc101c3d8e71c7da04a7ae0c9b630
    efr32mg24a010f768im40.h ea66ca814c142aa2cd6cd40ebc6c40fd2db1e6e80979361638b9b0e84105c3bb
    efr32mg24a010f768im48.h aed7c1270d0139a5dd82a71a43a6d5ffa8530323cfce3624483ef3ad900a00bb
    efr32mg24a020f1024im40.h 44b4f0c6f840b3b6faf311147b96e9974a2c813f2f7e7fbe108330aebea230e8
    efr32mg24a020f1024im48.h ad002dcfc3d5eac7a071309631497426f4d3a410b9ef64e126b6ab82740f479b
    efr32mg24a020f1536gm40.h abb417ffe3118231f1e49ec282cc7ffeb567ba6bfc0481d7d7edd0f3b47e10f3
    efr32mg24a020f1536gm48.h f18fccc43e20f6d26fa665ad01a6ecf13a52d93a4c29e402f94aecb840032fd4
    efr32mg24a020f1536im40.h 913b86729200241ae675186a2b559a2834145bfdf70d39466ef3cc43cc51fc63
    efr32mg24a020f1536im48.h e18df1df810778d8b12822e07d1f92c7e498c61f127c217b70d14b3a717f53fd
    efr32mg24a020f768im40.h 4051468e48c438791e1daea715c6e8917a91e190341315feb4aa966510ad717c
    efr32mg24a021f1024im40.h ebb7b38338afa8f82412a95a6940d69f213f8601febee5c2f4a6c2e5cd933df4
    efr32mg24a110f1024im48.h b9d7ea0aacc262c0bab8c48254bcd16ba70d7aa7448463c51080a63d8059e582
    efr32mg24a110f1536gm48.h deea41be617192e42981dc4a235610f308f18bd39ce91b7c0e1cdcf050a75be7
    efr32mg24a111f1536gm48.h c74679ea70cbcbbcb73dfe796fff52f4cf7cc3fd90e3a668aeb4c26d907a61cb
    efr32mg24a120f1536gm48.h 30e612087546d482b3c70739e4260428c153599502ac4d45222a9249bedcef52
    efr32mg24a121f1536gm48.h 9280be585cf0ea40a48074572ca54ee4e4bfc42d4365f56581a5dc273ed23012
    efr32mg24a410f1536im40.h af6c5ff4eec9b692ba33b77d91d3353bb5b314687c386f1fcf6a9caea8608cf4
    efr32mg24a410f1536im48.h 2a8e8d1fb25e27e9acf00824e7f0a3c426772eb0f715af6335d1620c17fac016
    efr32mg24a420f1536im40.h be8f867c79f6f528448f5362036a7e6c20e7482fe17f73c4357209669f039932
    efr32mg24a420f1536im48.h cab89edae108c99ffccb6086cda81158386f877d33669772cf10962ca15af27a
    efr32mg24a610f1536im40.h 51dfcde7d79785f05c842939625fb12d13468f2b6a21d4e00986bd814f06d9a2
    efr32mg24a620f1536im40.h 29070fc36e2980ccb97247a86eba4fd8359fc2759dcf9e157f3ad08525340400
    efr32mg24b010f1024im48.h 3ee451cb6fbdf074d26854ae650aac218a121f5911ef4924a7cdaa80c8b93b8d
    efr32mg24b010f1536im40.h 04b7623a15aec201096677dfdd1bbcd5b08f63d815621d1047020e8e3dd52748
    efr32mg24b010f1536im48.h ae13c53407785bb3ffa397a01fa5182ab03a028bfff8860d52b387358ca5bca5
    efr32mg24b020f1024im48.h f17a829255cb5d03e5f72f6a4dc92257be1eb5a02f2c6c79ea434b1723bdef90
    efr32mg24b020f1536im40.h 45e0a3965a895248178d4e505744f8fa5adfb580e4dd4703fd923e8378347883
    efr32mg24b020f1536im48.h bb63ff822f20db5f1926774222cdc766a296334ac83401f5fb467b6754bfe378
    efr32mg24b110f1536gm48.h f256faa122255e408eb6d7509fe799349c24824d372ed6eab68fc57e8964fbb8
    efr32mg24b110f1536im48.h dbdfa97756765ed4571973067835017bedb2e15fbe28913ca21a0583735332d7
    efr32mg24b120f1536im48.h 07abd770629d8118cba21f8fcc6bb0ed51bdc68b2104b45893aeb2e2671f5aaf
    efr32mg24b210f1536im40.h 0dda429452009686169fc86c56b29123babea9cea45e47cb2a7a30a2168a65d7
    efr32mg24b210f1536im48.h 91135ee562578eba51cf1004619f00bc2b4ebb8fa1a52c28c5a14dfe8fb33990
    efr32mg24b220f1536im48.h d3983d1a0d08dbc692ba1e5719ce9b1bfba03d3b3079271fb5f2e67eafb8bf46
    efr32mg24b310f1536im48.h b2dabf5405f6e36a8a782d62c16ea96010f11eaadcd6d7af1fc6b0d1e439d0af
    efr32mg24b610f1536im40.h 8d17d185fde3e3d9ee9c6f4dcaef7525925b747a4e0fb350c59663b296f0e328
    em_device.h 2628692cad1364e4f0ece3a24b65582f7853476c786bb98a7113e25fc8374001
    system_efr32mg24.h 551e5f5df05bf3fce282a3e0c8aea8d8c8641abd8a153b0d23cbf4992822397c
)
else()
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
endif()
list(LENGTH SILABS_FILES N)
math(EXPR LAST "${N} - 1")
foreach(I RANGE 0 ${LAST} 2)
    math(EXPR J "${I} + 1")
    list(GET SILABS_FILES ${I} FILE)
    list(GET SILABS_FILES ${J} HASH)
    if(FILE MATCHES "^efr32mg24[ab]" AND NOT FILE STREQUAL "${CRAFT_CHIP}.h")     # of the many parts, only this one
        continue()
    endif()
    if(NOT EXISTS ${SILABS_INCLUDE}/${FILE})
        craft_fetch(https://raw.githubusercontent.com/SiliconLabs/simplicity_sdk/${SILABS_SDK_TAG}/platform/Device/SiliconLabs/${SILABS_FOLDER}/Include/${FILE}
            ${SILABS_INCLUDE}/${FILE} ${HASH})
    endif()
endforeach()

if(CHIP_FAMILY STREQUAL "efr32mg24")
    if(NOT EXISTS ${SILABS_INCLUDE}/${CRAFT_CHIP}.h)
        message(FATAL_ERROR "CRAFT_CHIP ${CRAFT_CHIP}: no such EFR32MG24 part")
    endif()
    file(STRINGS ${SILABS_INCLUDE}/${CRAFT_CHIP}.h SIZE REGEX "#define +SRAM_SIZE ")
    string(REGEX MATCH "0x[0-9A-F]+" CHIP_RAM "${SIZE}")
endif()

# The radio library of a SiMG301 (RAIL: its headers and the compiled file, all under the Zlib licence), for ++radio
option(CRAFT_RADIO154 "++radio: IEEE 802.15.4 on a SiMG301" ${CRAFT_SERIES3})
if(CRAFT_RADIO154)
    if(NOT CRAFT_SERIES3)
        message(FATAL_ERROR "CRAFT_RADIO154: the radio is only supported on a SiMG301 yet")
    endif()
    get_filename_component(SILABS_RAIL ${SILABS_INCLUDE}/../../rail-sixg301 ABSOLUTE)
    set(SILABS_RAIL_TAG v2025.6.2)
    set(RAIL_FILES
    common/inc/sl_code_classification.h
        0be32b43bf82fab9a64af3134521a3bbf04ac3b3c7d044047863026e77ca2e3f
    common/inc/sl_status.h
        3cfc83987b05f3f12aec3180bb1df82dee44bacbafe317aec62b7049b6bdf5bb
    common/inc/sli_code_classification.h
        7de5f7d88537dc1646a96671c15b68d518056b2ce253339ac97ca321fd72f2b3
    radio/rail_lib/chip/efr32/sixg3xx/rail_chip_specific.h
        b96c6e251c41f79803274f51b5c01f19b18be9e3d23904460029609b5176d9b8
    radio/rail_lib/chip/efr32/sixg3xx/sl_rail_chip_specific.h
        f3b3f8c5680bf32f43e651123d8a83145cd5b2e79aa05689c92890d55d4fc88d
    radio/rail_lib/common/rail.h
        dcbe6942527f8ba37361e6844c0ed2da17a95bbfa5f9ad78c18bc9710a78e891
    radio/rail_lib/common/rail_assert_error_codes.h
        cce109c00ba88670cde095af389a96f0eee4e8cfe1fc5a6188533061d7ead52c
    radio/rail_lib/common/rail_features.h
        03172dc4f93e82eec8f6b53ea5742a633b2e7e19189b3abce9b1f7a64eb43ab1
    radio/rail_lib/common/rail_types.h
        c064bc0daff6016d556d3fe0d7ae469c4c7013ba8360c1546585bc972fb9035c
    radio/rail_lib/common/sl_rail.h
        f8a454ab4efbd164ce0985af9204da0314de47de875e9f620fff61a92f2cddaf
    radio/rail_lib/common/sl_rail_assert_error_codes.h
        5a83be96d992199bc929a93173b4a5f4543c5a665530e150e96be940e4a1fe3a
    radio/rail_lib/common/sl_rail_features.h
        78a357c9b5617ada5453b3cb896d26983edd8a81c3fd96e896858f023c47056f
    radio/rail_lib/common/sl_rail_types.h
        6d3d0eeb77e6c196be73da06d53fc9e4ce04649209c9057173061b55d5fafc8e
    radio/rail_lib/protocol/ieee802154/rail_ieee802154.h
        301db92ba2523b3572401392f9f108ea4537cc35eaca3ec50b0b5e0604815744
    radio/rail_lib/protocol/ieee802154/sl_rail_ieee802154.h
        af07f643a2952f8331c4d03ff879555f7737fc7663801b316eb106d2b1617c5e
    radio/rail_lib/autogen/librail_release/librail_sixg301_gcc_release.a
        9c14a6b502de88f97e9bb5228869a866102e7caf8c6d0b85d69298c46f833db3
    )
    list(LENGTH RAIL_FILES N)
    math(EXPR LAST "${N} - 1")
    foreach(I RANGE 0 ${LAST} 2)
        math(EXPR J "${I} + 1")
        list(GET RAIL_FILES ${I} FILE)
        list(GET RAIL_FILES ${J} HASH)
        get_filename_component(NAME ${FILE} NAME)
        set(FROM https://raw.githubusercontent.com/SiliconLabs/simplicity_sdk/${SILABS_RAIL_TAG}/platform/${FILE})
        if(NAME MATCHES "\\.a$")        # the SDK keeps its libraries in Git LFS, on a server of Silicon Labs, by their hash
            set(FROM https://artifacts.silabs.net/api/lfs/gsdk/object/${HASH})
        endif()
        if(NOT EXISTS ${SILABS_RAIL}/${NAME})
            craft_fetch(${FROM} ${SILABS_RAIL}/${NAME} ${HASH})
        endif()
    endforeach()
endif()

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
    if(CRAFT_HIGH)
        if(NOT CRAFT_HIGH MATCHES "^P([A-D])([0-9]+)$")
            message(FATAL_ERROR "CRAFT_HIGH ${CRAFT_HIGH}: a pin like PB0")
        endif()
        string(FIND "ABCD" ${CMAKE_MATCH_1} PORT_N)
        list(APPEND PIN_DEFS CRAFT_HIGH_PORT=${PORT_N} CRAFT_HIGH_PIN=${CMAKE_MATCH_2})
    endif()
    if(NOT CRAFT_UART MATCHES "^P([A-D])([0-9]+),P([A-D])([0-9]+)$")
        message(FATAL_ERROR "CRAFT_UART ${CRAFT_UART}: TX and RX pins, like PA5,PA6")
    endif()
    string(FIND "ABCD" ${CMAKE_MATCH_1} TX_PORT)
    string(FIND "ABCD" ${CMAKE_MATCH_3} RX_PORT)
    list(APPEND PIN_DEFS CRAFT_TX_PORT=${TX_PORT} CRAFT_TX_PIN=${CMAKE_MATCH_2} CRAFT_RX_PORT=${RX_PORT} CRAFT_RX_PIN=${CMAKE_MATCH_4})

    configure_file(${CRAFTCORE_EFR32}/link.ld.in ${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld @ONLY)
    craft_ram_run(${CMAKE_CURRENT_BINARY_DIR}/craft_link.ld)
    target_sources(${TARGET} PRIVATE
        ${CRAFTCORE_COMMON}/line.c ${CRAFTCORE_COMMON}/id.c
        ${CRAFTCORE_EFR32}/src/startup.c ${CRAFTCORE_EFR32}/src/efr32.c ${CRAFTCORE_COMMON}/hal.c ${CRAFTCORE_EFR32}/src/hal.c ${CRAFTCORE_EFR32}/src/periph.c
        ${CRAFTCORE_COMMON}/log.c ${CRAFTCORE_EFR32}/src/log.c)
    if(CRAFT_SERIES3)
        target_sources(${TARGET} PRIVATE ${CRAFTCORE_EFR32}/src/engine.c)
    endif()
    target_include_directories(${TARGET} PRIVATE ${CRAFTCORE_COMMON} ${CRAFTCORE_EFR32}/src ${CRAFTCORE_EFR32}/src/compat
        ${SILABS_INCLUDE} ${cmsis_core_SOURCE_DIR}/CMSIS/Core/Include)
    target_compile_definitions(${TARGET} PRIVATE
        CRAFT_VERSION="${CF_VERSION}" CRAFT_FW="fw-efr32" CRAFT_TARGET="${CRAFT_BOARD_NAME}" CRAFT_RADIO=0
        ${CHIP_DEFINE}=1 $<$<BOOL:${CRAFT_SERIES3}>:SL_TRUSTZONE_SECURE=1> $<$<BOOL:${CRAFT_CODE_IN_RAM}>:CRAFT_CODE_IN_RAM=1> CRAFT_CHIP_HEADER="${CRAFT_CHIP}.h" ${PIN_DEFS} ${LOG_DEFS})
    if(CRAFT_RADIO154)
        target_sources(${TARGET} PRIVATE ${CRAFTCORE_COMMON}/ieee154.c ${CRAFTCORE_EFR32}/src/radio154.c ${CRAFTCORE_EFR32}/src/rail_glue.c)
        target_include_directories(${TARGET} PRIVATE ${SILABS_RAIL})
        target_compile_definitions(${TARGET} PRIVATE CRAFT_RADIO154=1)
        target_link_libraries(${TARGET} PRIVATE ${SILABS_RAIL}/librail_sixg301_gcc_release.a)
    endif()
    if(CRAFT_SERIES3 OR CHIP_FAMILY STREQUAL "efr32mg24")   # the radio library passes floating-point numbers in the FPU's registers
        set(CPU -mcpu=cortex-m33 -mthumb -mfloat-abi=hard -mfpu=fpv5-sp-d16)
    else()
        set(CPU -mcpu=cortex-m33 -mthumb -mfloat-abi=soft)
    endif()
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
