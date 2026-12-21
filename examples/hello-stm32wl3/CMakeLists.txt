# SPDX-License-Identifier: Apache-2.0
# hello for a NUCLEO-WL33CC1:
#   cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=../../fw-stm32wl3/toolchain.cmake
#   ninja -C build                      -> build/hello.bin, to install through the board's own ST-LINK
cmake_minimum_required(VERSION 3.24)
project(hello C)

set(CRAFTCORE_PATH ${CMAKE_CURRENT_LIST_DIR}/../.. CACHE PATH "craftcore")
set(HELLO_VERSION "0.1.1" CACHE STRING "Firmware version")
include(${CRAFTCORE_PATH}/fw-stm32wl3/craftcore.cmake)

add_executable(hello main.c)
craft_firmware(hello VERSION ${HELLO_VERSION})
target_compile_definitions(hello PRIVATE HELLO_BUTTON="PA0" HELLO_BUTTON_LOW)    # B1, to ground when pressed
