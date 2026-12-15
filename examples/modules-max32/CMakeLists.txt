# SPDX-License-Identifier: Apache-2.0
# a program that takes modules, for a MAX32657EVKIT:
#   cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=../../fw-max32/toolchain.cmake
#   ninja -C build                      -> build/modules.bin, to install with the console's Debug probe, and build/*.cmod
cmake_minimum_required(VERSION 3.24)
project(modules C)

set(CRAFTCORE_PATH ${CMAKE_CURRENT_LIST_DIR}/../.. CACHE PATH "craftcore")
include(${CRAFTCORE_PATH}/fw-max32/craftcore.cmake)

add_executable(modules main.c)
craft_firmware(modules VERSION 0.1.0)
craft_modules(modules)
craft_module(modules i2c_gpio modules/i2c_gpio.c)
craft_module(modules adxl367 modules/adxl367.c)
craft_module(modules tilt modules/tilt.c)
