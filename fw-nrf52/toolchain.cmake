# SPDX-License-Identifier: Apache-2.0
# Arm's GCC for bare-metal Cortex-M: give this file as CMAKE_TOOLCHAIN_FILE when configuring a device for an STM32 or an nRF52.
# The compiler is found on PATH, or under ARM_TOOLCHAIN (the folder holding bin/arm-none-eabi-gcc).
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
if(DEFINED ENV{ARM_TOOLCHAIN})
    set(PREFIX $ENV{ARM_TOOLCHAIN}/bin/arm-none-eabi-)
else()
    set(PREFIX arm-none-eabi-)
endif()
set(CMAKE_C_COMPILER ${PREFIX}gcc)
set(CMAKE_ASM_COMPILER ${PREFIX}gcc)
set(CMAKE_OBJCOPY ${PREFIX}objcopy CACHE FILEPATH "")
set(CMAKE_SIZE ${PREFIX}size CACHE FILEPATH "")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
