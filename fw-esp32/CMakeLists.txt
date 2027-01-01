# SPDX-License-Identifier: Apache-2.0
# craftcore as a component of ESP-IDF: see craftcore.cmake beside this file
idf_component_register(
    SRCS ../common/line.c ../common/id.c ../common/hal.c ../common/log.c ../common/delta.c src/esp32.c src/start.c src/log.c src/hal.c src/periph.c src/fw.c src/net.c src/ble.c
    INCLUDE_DIRS ../common
    PRIV_INCLUDE_DIRS src
    PRIV_REQUIRES app_update bootloader_support bt esp_adc esp_driver_gpio esp_driver_gptimer esp_driver_ledc esp_driver_spi
        esp_driver_tsens
        esp_driver_uart esp_driver_usb_serial_jtag esp_event esp_hw_support esp_netif esp_partition esp_system esp_timer
        esp_wifi lwip mbedtls nvs_flash)
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    CRAFT_VERSION="$ENV{CRAFT_VERSION}" CRAFT_FW="fw-esp32" CRAFT_TARGET="$ENV{CRAFT_BOARD}"
    CRAFT_HAL_WAIT_US=1)
# The log of events: the program asks for it with #if CRAFT_LOG too
if(NOT "$ENV{CRAFT_LOG_WHERE}" STREQUAL "0")
    target_compile_definitions(${COMPONENT_LIB} PUBLIC CRAFT_LOG=$ENV{CRAFT_LOG_WHERE})
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CRAFT_LOG_WORD_ELSEWHERE=1
        "CRAFT_NOINIT=__attribute__((section(\".rtc_noinit\")))")
endif()
# A fault's address, on its way into ESP-IDF's panic handler (src/start.c)
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
# The UARTs a program may open: all but UART0 (the chip's messages, or the line protocol on an ESP32); C3 and C6 have one
idf_build_get_property(target IDF_TARGET)
if(target STREQUAL "esp32c3" OR target STREQUAL "esp32c6")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CRAFT_UARTS=1)
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CRAFT_UARTS=2)
endif()
if(NOT "$ENV{CRAFT_LED}" STREQUAL "")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CRAFT_LED_PIN=$ENV{CRAFT_LED})
endif()
