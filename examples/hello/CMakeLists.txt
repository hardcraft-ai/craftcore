# SPDX-License-Identifier: Apache-2.0
# hello: a Raspberry Pi Pico to try craftcore with, from a browser and nothing else installed.
#   cmake -S . -B build -G Ninja -DPICO_SDK_PATH=/path/to/pico-sdk -DPICO_BOARD=pico   (pico, pico_w, pico2, pico2_w, pimoroni_tiny2040_2mb)
#   ninja -C build      -> hello.uf2, and on an RP2040 hello-full.uf2 (with the update bootloader) and hello.fw
cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico CACHE STRING "Board type")
if(NOT PICO_SDK_PATH)
    set(PICO_SDK_PATH $ENV{PICO_SDK_PATH})
endif()
if(NOT PICO_SDK_PATH)
    message(FATAL_ERROR "Set PICO_SDK_PATH to a Pico SDK checkout")
endif()
include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(hello C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

set(HELLO_VERSION "0.1.0" CACHE STRING "Firmware version")
# This example lives in craftcore itself; a device of its own fetches craftcore (see craftcore's README).
set(CRAFTCORE_PATH ${CMAKE_CURRENT_LIST_DIR}/../.. CACHE PATH "craftcore")
include(${CRAFTCORE_PATH}/fw-pico/craftcore.cmake)

add_executable(hello main.c)
target_compile_definitions(hello PRIVATE
    USBD_MANUFACTURER="Hardcraft"
    USBD_PRODUCT="Hardcraft hello"
    CYW43_HOST_NAME="hello"
)
target_compile_options(hello PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(hello hardware_adc pico_bootrom)
craft_firmware(hello VERSION ${HELLO_VERSION})
