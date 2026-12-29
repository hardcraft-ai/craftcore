# SPDX-License-Identifier: Apache-2.0
# hello for an EFR32MG22 board (the xG22 Explorer Kit as it is), or with -DCRAFT_CHIP=efr32mg24b220f1536im48 for an EFR32MG24
# one (the xG24 Pro Kit as it is) or -DCRAFT_CHIP=simg301m104lil for a SiMG301 one (the SixG301 Explorer Kit as it is):
#   cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=../../fw-stm32/toolchain.cmake
#   ninja -C build                      -> build/hello.bin, to install with the console's Debug probe (the kit's J-Link)
cmake_minimum_required(VERSION 3.24)
project(hello C)

set(CRAFTCORE_PATH ${CMAKE_CURRENT_LIST_DIR}/../.. CACHE PATH "craftcore")
set(HELLO_VERSION "0.1.1" CACHE STRING "Firmware version")
include(${CRAFTCORE_PATH}/fw-efr32/craftcore.cmake)

add_executable(hello ../hello/main.c)          # the same program for every board
craft_firmware(hello VERSION ${HELLO_VERSION})
