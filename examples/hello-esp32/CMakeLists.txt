# SPDX-License-Identifier: Apache-2.0
# hello for an ESP32-S3 or ESP32 board, built with Espressif's ESP-IDF v5.5 (its export.sh first):
#   cmake -S . -B build -G Ninja -DCRAFT_BOARD=feather_esp32s3      (or maker_esp32, esp32s3, esp32)
#   ninja -C build      -> hello-full.bin for the first installation, hello.fw for ++fw
cmake_minimum_required(VERSION 3.16)
set(CRAFT_VERSION 0.1.0 CACHE STRING "Firmware version")
include(${CMAKE_CURRENT_LIST_DIR}/../../fw-esp32/craftcore.cmake)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(hello C CXX ASM)
craft_images()
