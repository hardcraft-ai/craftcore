# SPDX-License-Identifier: Apache-2.0
# A program that takes modules, and some modules, for any board (a board's options as in its hello example):
#   cmake -S . -B build -G Ninja -DCRAFT_PLATFORM=max32 -DCMAKE_TOOLCHAIN_FILE=../../fw-max32/toolchain.cmake
#   (a Pico: -DCRAFT_PLATFORM=pico -DPICO_SDK_PATH=/path/to/pico-sdk -DPICO_BOARD=pico, and no toolchain file)
#   ninja -C build                      -> build/modules.bin or .hex, and build/*.cmod for tools/mod/insmod.py
# MODULES_BUILTIN puts the module "pins" into the program; MODULES_RAM is the room for loaded ones, in bytes.
cmake_minimum_required(VERSION 3.24)
set(CRAFT_PLATFORM "max32" CACHE STRING "stm32, nrf52, efr32, cc26x2, max32 or pico")
set(MODULES_RAM 16384 CACHE STRING "bytes for loaded modules")
option(MODULES_BUILTIN "the module pins compiled in" OFF)
if(CRAFT_PLATFORM STREQUAL "pico")
    set(PICO_BOARD pico CACHE STRING "Board type")
    if(NOT PICO_SDK_PATH)
        message(FATAL_ERROR "Set PICO_SDK_PATH to a Pico SDK checkout")
    endif()
    include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)
    project(modules C CXX ASM)
    set(CMAKE_C_STANDARD 11)
    pico_sdk_init()
else()
    project(modules C)
endif()

set(CRAFTCORE_PATH ${CMAKE_CURRENT_LIST_DIR}/../.. CACHE PATH "craftcore")
include(${CRAFTCORE_PATH}/fw-${CRAFT_PLATFORM}/craftcore.cmake)

add_executable(modules main.c)
if(CRAFT_PLATFORM STREQUAL "pico")
    target_compile_definitions(modules PRIVATE USBD_MANUFACTURER="Hardcraft" USBD_PRODUCT="Hardcraft modules" CYW43_HOST_NAME="modules")
endif()
craft_firmware(modules VERSION 0.1.0)
craft_modules(modules)
target_compile_definitions(modules PRIVATE MODULES_RAM=${MODULES_RAM})
if(MODULES_BUILTIN)
    target_sources(modules PRIVATE modules/pins.c)
    target_compile_definitions(modules PRIVATE MODULES_BUILTIN=1)
else()
    craft_module(modules pins modules/pins.c)
endif()
craft_module(modules adxl367 modules/adxl367.c)
craft_module(modules tilt modules/tilt.c)

# Drivers that live beside their hardware, in ModuleCraft (github.com/hardcraft-ai/modulecraft): -DMODULECRAFT=/path/to/it
# builds each modules/ID/NAME.c as NAME.cmod
set(MODULECRAFT "" CACHE PATH "a checkout of ModuleCraft, for its drivers")
if(MODULECRAFT)
    file(GLOB DRIVERS CONFIGURE_DEPENDS ${MODULECRAFT}/modules/*/*.c)
    foreach(D ${DRIVERS})
        get_filename_component(N ${D} NAME_WE)
        craft_module(modules ${N} ${D})
    endforeach()
endif()
