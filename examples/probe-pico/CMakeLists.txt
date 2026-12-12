# SPDX-License-Identifier: Apache-2.0
# probe-pico: a Raspberry Pi Pico as a CMSIS-DAP (v2) SWD probe, for the browser console's Debug probe section
# and for any debugger that speaks CMSIS-DAP.
#   cmake -S . -B build -G Ninja -DPICO_SDK_PATH=/path/to/pico-sdk -DPICO_BOARD=pico   (pico or pico2)
#   ninja -C build      -> probe-pico.uf2
cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico CACHE STRING "Board type")
if(NOT PICO_SDK_PATH)
    set(PICO_SDK_PATH $ENV{PICO_SDK_PATH})
endif()
if(NOT PICO_SDK_PATH)
    message(FATAL_ERROR "Set PICO_SDK_PATH to a Pico SDK checkout")
endif()
include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(probe_pico C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

set(PROBE_VERSION "0.1.0" CACHE STRING "Firmware version")
add_executable(probe-pico main.c dap.c usb.c)
target_include_directories(probe-pico PRIVATE ${CMAKE_CURRENT_LIST_DIR})
target_compile_definitions(probe-pico PRIVATE PROBE_VERSION="${PROBE_VERSION}")
target_compile_options(probe-pico PRIVATE -Wall -Wextra -Wno-unused-parameter -O2)
target_link_libraries(probe-pico pico_stdlib pico_unique_id hardware_watchdog hardware_adc tinyusb_device tinyusb_board)
pico_add_extra_outputs(probe-pico)
