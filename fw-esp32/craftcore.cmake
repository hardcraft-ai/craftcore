# SPDX-License-Identifier: Apache-2.0
# craftcore for the ESP32 family, on Espressif's ESP-IDF (v5.5). In the project's CMakeLists.txt, before IDF's own file:
#
#     cmake_minimum_required(VERSION 3.16)
#     set(CRAFT_VERSION 0.1.0)
#     include(/path/to/craftcore/fw-esp32/craftcore.cmake)
#     include($ENV{IDF_PATH}/tools/cmake/project.cmake)
#     project(mydevice)
#     craft_images()
#
# and in main/CMakeLists.txt: idf_component_register(SRCS main.c REQUIRES fw-esp32). main.c has app_main(), which calls
# craft_init() once and craft_poll() for ever.
#
#   CRAFT_BOARD   feather_esp32s3 (the default): Adafruit's ESP32-S3 Feather; maker_esp32: Cytron's
#                 Maker ESP32; xiao_esp32c3, xiao_esp32c6: Seeed's XIAO boards (their LEDs are left alone);
#                 esp32s3, esp32, esp32c3 or esp32c6: any board with the chip, no LED
#
#   CRAFT_LOG     where the log of events is (++log): flash (the default: the last 8 kB of the partition for data, over
#                 a power cut and an update), ram (the newest 8 events, over a restart alone) or off
#
# craft_images() adds <project>-full.bin (bootloader, partition table and program, for the first installation at
# address 0, or 0x1000 on an ESP32) and <project>.fw (the program alone, for ++fw).
set(CRAFTCORE_ESP32 ${CMAKE_CURRENT_LIST_DIR})
set(CRAFT_BOARD "feather_esp32s3" CACHE STRING "feather_esp32s3, maker_esp32, xiao_esp32c3, xiao_esp32c6, esp32s3, esp32, esp32c3 or esp32c6")
set(CRAFT_LED "")
set(CRAFT_LOG "flash" CACHE STRING "The log of events: flash, ram or off")
if(CRAFT_LOG STREQUAL "flash")
    set(ENV{CRAFT_LOG_WHERE} 2)
elseif(CRAFT_LOG STREQUAL "ram")
    set(ENV{CRAFT_LOG_WHERE} 1)
elseif(CRAFT_LOG STREQUAL "off")
    set(ENV{CRAFT_LOG_WHERE} 0)
else()
    message(FATAL_ERROR "CRAFT_LOG '${CRAFT_LOG}': flash, ram or off")
endif()
if(CRAFT_BOARD STREQUAL "feather_esp32s3")
    set(CRAFT_CHIP esp32s3)
    set(CRAFT_LED 13)
elseif(CRAFT_BOARD STREQUAL "maker_esp32")
    set(CRAFT_CHIP esp32)
    set(CRAFT_LED 2)
elseif(CRAFT_BOARD STREQUAL "xiao_esp32c3")
    set(CRAFT_CHIP esp32c3)
elseif(CRAFT_BOARD STREQUAL "xiao_esp32c6")
    set(CRAFT_CHIP esp32c6)
elseif(CRAFT_BOARD MATCHES "^esp32(s3|c3|c6)?$")
    set(CRAFT_CHIP ${CRAFT_BOARD})
else()
    message(FATAL_ERROR "CRAFT_BOARD ${CRAFT_BOARD}: feather_esp32s3, maker_esp32, xiao_esp32c3, xiao_esp32c6, esp32s3, esp32, esp32c3 or esp32c6")
endif()
if(NOT CRAFT_VERSION)
    message(FATAL_ERROR "set(CRAFT_VERSION x.y.z) before craftcore.cmake")
endif()

set(IDF_TARGET ${CRAFT_CHIP} CACHE STRING "")
set(PROJECT_VER ${CRAFT_VERSION})
list(APPEND EXTRA_COMPONENT_DIRS ${CRAFTCORE_ESP32})
list(APPEND SDKCONFIG_DEFAULTS ${CRAFTCORE_ESP32}/sdkconfig.defaults)
if(EXISTS ${CMAKE_SOURCE_DIR}/sdkconfig.defaults)
    list(APPEND SDKCONFIG_DEFAULTS ${CMAKE_SOURCE_DIR}/sdkconfig.defaults)
endif()
set(SDKCONFIG ${CMAKE_BINARY_DIR}/sdkconfig)    # each build folder its own board
# IDF takes the partition table's path from the project's folder
file(RELATIVE_PATH CRAFT_PARTITIONS ${CMAKE_SOURCE_DIR} ${CRAFTCORE_ESP32}/partitions.csv)
file(WRITE ${CMAKE_BINARY_DIR}/craft.defaults "CONFIG_PARTITION_TABLE_CUSTOM=y\nCONFIG_PARTITION_TABLE_CUSTOM_FILENAME=\"${CRAFT_PARTITIONS}\"\n")
list(APPEND SDKCONFIG_DEFAULTS ${CMAKE_BINARY_DIR}/craft.defaults)
# What fw-esp32/CMakeLists.txt reads, also in IDF's first pass over the components, which sees no variables of ours
set(ENV{CRAFT_VERSION} ${CRAFT_VERSION})
set(ENV{CRAFT_BOARD} ${CRAFT_BOARD})
set(ENV{CRAFT_LED} "${CRAFT_LED}")

function(craft_images)
    idf_build_get_property(PYTHON PYTHON)
    set(P ${CMAKE_PROJECT_NAME})
    set(AT 0x0)
    if(CRAFT_CHIP STREQUAL "esp32")
        set(AT 0x1000)
    endif()
    add_custom_target(craft-images ALL
        COMMAND ${PYTHON} ${CRAFTCORE_ESP32}/tools/pack.py --bootloader bootloader/bootloader.bin --bootloader-at ${AT}
                --partitions partition_table/partition-table.bin --otadata ota_data_initial.bin --app ${P}.bin
                --version ${CRAFT_VERSION} --target ${CRAFT_BOARD} --full ${P}-full.bin --fw ${P}.fw
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR} VERBATIM)
    add_dependencies(craft-images app bootloader partition_table_bin blank_ota_data)
endfunction()
