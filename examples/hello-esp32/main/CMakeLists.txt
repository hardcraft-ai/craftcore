# SPDX-License-Identifier: Apache-2.0
idf_component_register(SRCS ../../hello/main.c REQUIRES fw-esp32)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra)
