# SPDX-License-Identifier: Apache-2.0
# craftcore as a component of ESP-IDF: see craftcore.cmake beside this file
idf_component_register(
    SRCS ../common/line.c ../common/id.c ../common/hal.c src/esp32.c src/hal.c src/periph.c src/fw.c src/net.c src/ble.c
    INCLUDE_DIRS ../common
    PRIV_INCLUDE_DIRS src
    PRIV_REQUIRES app_update bootloader_support bt esp_adc esp_driver_gpio esp_driver_gptimer esp_driver_ledc esp_driver_spi
        esp_driver_uart esp_driver_usb_serial_jtag esp_event esp_hw_support esp_netif esp_system esp_timer
        esp_wifi lwip mbedtls nvs_flash)
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    CRAFT_VERSION="$ENV{CRAFT_VERSION}" CRAFT_FW="fw-esp32" CRAFT_TARGET="$ENV{CRAFT_BOARD}"
    CRAFT_HAL_WAIT_US=1 CRAFT_UARTS=2)
if(NOT "$ENV{CRAFT_LED}" STREQUAL "")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CRAFT_LED_PIN=$ENV{CRAFT_LED})
endif()
