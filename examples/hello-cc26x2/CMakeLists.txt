# SPDX-License-Identifier: Apache-2.0
# hello for a CC2652R LaunchPad:
#   cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=../../fw-cc26x2/toolchain.cmake
#   ninja -C build                      -> build/hello.hex, to install with the console's Debug probe (the LaunchPad's XDS110)
cmake_minimum_required(VERSION 3.24)
project(hello C)

set(CRAFTCORE_PATH ${CMAKE_CURRENT_LIST_DIR}/../.. CACHE PATH "craftcore")
set(HELLO_VERSION "0.1.1" CACHE STRING "Firmware version")
include(${CRAFTCORE_PATH}/fw-cc26x2/craftcore.cmake)

add_executable(hello ../hello/main.c)          # the same program for every board
craft_firmware(hello VERSION ${HELLO_VERSION})
