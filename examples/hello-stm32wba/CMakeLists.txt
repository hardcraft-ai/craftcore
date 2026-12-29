# SPDX-License-Identifier: Apache-2.0
# hello for a NUCLEO-WBA55CG:
#   cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=../../fw-stm32wba/toolchain.cmake
#   ninja -C build                      -> build/hello.bin, to install through the board's own ST-LINK
cmake_minimum_required(VERSION 3.24)
project(hello C)

set(CRAFTCORE_PATH ${CMAKE_CURRENT_LIST_DIR}/../.. CACHE PATH "craftcore")
set(HELLO_VERSION "0.1.2" CACHE STRING "Firmware version")
include(${CRAFTCORE_PATH}/fw-stm32wba/craftcore.cmake)

add_executable(hello main.c)
craft_firmware(hello VERSION ${HELLO_VERSION})
target_compile_definitions(hello PRIVATE HELLO_BUTTON="PC13" HELLO_BUTTON_LOW)   # B1, to ground when pressed
