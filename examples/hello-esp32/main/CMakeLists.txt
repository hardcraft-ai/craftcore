# SPDX-License-Identifier: Apache-2.0
idf_component_register(SRCS main.c REQUIRES fw-esp32 PRIV_REQUIRES esp_driver_tsens)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra)
