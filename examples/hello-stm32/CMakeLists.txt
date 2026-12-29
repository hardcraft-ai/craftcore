# SPDX-License-Identifier: Apache-2.0
# hello for an STM32 board with USB:
#   cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=../../fw-stm32/toolchain.cmake -DCRAFT_CHIP=stm32f072xb [-DCRAFT_LED=PA5]
#   ninja -C build                      -> build/hello.bin, to install over DFU (the console, or dfu-util)
cmake_minimum_required(VERSION 3.24)
project(hello C)

set(CRAFTCORE_PATH ${CMAKE_CURRENT_LIST_DIR}/../.. CACHE PATH "craftcore")
set(HELLO_VERSION "0.1.0" CACHE STRING "Firmware version")
include(${CRAFTCORE_PATH}/fw-stm32/craftcore.cmake)

add_executable(hello ../hello/main.c)          # the same program for every board
craft_firmware(hello VERSION ${HELLO_VERSION})
