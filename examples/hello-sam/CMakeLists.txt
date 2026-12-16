# SPDX-License-Identifier: Apache-2.0
# hello for a SAM E51 or PIC32CM Curiosity Nano:
#   cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=../../fw-sam/toolchain.cmake
#   ninja -C build                      -> build/hello.bin, to install with the console's Debug probe (the board's own debugger)
cmake_minimum_required(VERSION 3.24)
project(hello C)

set(CRAFTCORE_PATH ${CMAKE_CURRENT_LIST_DIR}/../.. CACHE PATH "craftcore")
set(HELLO_VERSION "0.1.0" CACHE STRING "Firmware version")
include(${CRAFTCORE_PATH}/fw-sam/craftcore.cmake)

add_executable(hello main.c)
craft_firmware(hello VERSION ${HELLO_VERSION})
target_compile_definitions(hello PRIVATE HELLO_BUTTON="PA15")       # the button of the SAM E51 Curiosity Nano
