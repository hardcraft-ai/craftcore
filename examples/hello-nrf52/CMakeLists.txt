# SPDX-License-Identifier: Apache-2.0
# hello for an nRF52840 board with the Adafruit UF2 bootloader (Seeed XIAO nRF52840 and the like):
#   cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=../../fw-nrf52/toolchain.cmake [-DCRAFT_BOARD=xiao_nrf52840]
#   ninja -C build                      -> build/hello.uf2, for the board's drive (the console writes it, or copy it)
cmake_minimum_required(VERSION 3.24)
project(hello C)

set(CRAFTCORE_PATH ${CMAKE_CURRENT_LIST_DIR}/../.. CACHE PATH "craftcore")
set(HELLO_VERSION "0.1.1" CACHE STRING "Firmware version")
include(${CRAFTCORE_PATH}/fw-nrf52/craftcore.cmake)

add_executable(hello ../hello/main.c)          # the same program for every board
craft_firmware(hello VERSION ${HELLO_VERSION})
