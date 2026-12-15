# SPDX-License-Identifier: Apache-2.0
# Modules loaded into a running program (common/mod.h), built beside it:
#
#     craft_modules(mydevice)                          # the program takes modules: the loader into it
#     craft_module(mydevice sht40 drivers/sht40.c)     # sht40.cmod, for tools/mod/insmod.py
#
# after craft_firmware(mydevice …), whose compiler options and include folders the modules get.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(CRAFTMOD ${CMAKE_CURRENT_LIST_DIR}/../tools/mod/craftmod.py)
set(CRAFTMOD_COMMON ${CMAKE_CURRENT_LIST_DIR})

function(craft_modules TARGET)
    target_sources(${TARGET} PRIVATE ${CRAFTMOD_COMMON}/mod.c ${CRAFTMOD_COMMON}/store.c)
    if(EXISTS ${CRAFTCORE_FW}/src/store.c)       # the chip's flash for modules, where it is done
        target_sources(${TARGET} PRIVATE ${CRAFTCORE_FW}/src/store.c)
    endif()
endfunction()

function(craft_module TARGET NAME)
    set(SOURCES "")
    foreach(S ${ARGN})
        get_filename_component(S ${S} ABSOLUTE)
        list(APPEND SOURCES ${S})
    endforeach()
    set(OUT ${CMAKE_CURRENT_BINARY_DIR}/${NAME}.cmod)
    add_custom_command(OUTPUT ${OUT}
        COMMAND ${Python3_EXECUTABLE} ${CRAFTMOD} -o ${OUT} --cc ${CMAKE_C_COMPILER} ${SOURCES} --
            "$<TARGET_PROPERTY:${TARGET},CRAFT_CPU>"
            "-I$<JOIN:$<TARGET_PROPERTY:${TARGET},INCLUDE_DIRECTORIES>,;-I>"
            "-D$<JOIN:$<TARGET_PROPERTY:${TARGET},COMPILE_DEFINITIONS>,;-D>"
        DEPENDS ${SOURCES} ${CRAFTMOD} ${CRAFTMOD_COMMON}/mod.h ${CRAFTMOD_COMMON}/hal.h ${CRAFTMOD_COMMON}/craft.h
        COMMAND_EXPAND_LISTS VERBATIM)
    add_custom_target(${TARGET}_${NAME} ALL DEPENDS ${OUT})
endfunction()
