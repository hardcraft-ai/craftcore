# SPDX-License-Identifier: Apache-2.0
# hello for a board with an STM32L432 on USB:
#   cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=../../fw-stm32l4/toolchain.cmake [-DCRAFT_LED=PA5]
#   ninja -C build                      -> build/hello.bin, to install over DFU or through a debug probe
cmake_minimum_required(VERSION 3.24)
project(hello C)

set(CRAFTCORE_PATH ${CMAKE_CURRENT_LIST_DIR}/../.. CACHE PATH "craftcore")
set(HELLO_VERSION "0.1.0" CACHE STRING "Firmware version")
include(${CRAFTCORE_PATH}/fw-stm32l4/craftcore.cmake)

add_executable(hello ../hello/main.c)          # the same program for every board
craft_firmware(hello VERSION ${HELLO_VERSION})
