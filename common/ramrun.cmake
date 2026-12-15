# SPDX-License-Identifier: Apache-2.0
# CRAFT_RAM_RUN: link the program to run from RAM, for trying a change without writing the flash. A debug probe puts
# <target>.bin at the start of RAM and starts it (the console's t.runFromRam() in swd.js). Three quarters of the RAM
# take the program, the last quarter its data and stack. A restart (++rst, the watchdog, power) goes back to the
# program in the flash. The console's browser compiler does the same to the same script (ramScript() in webcc.js).
option(CRAFT_RAM_RUN "link to run from RAM, loaded by a debug probe" OFF)

function(craft_ram_run SCRIPT)
    if(NOT CRAFT_RAM_RUN)
        return()
    endif()
    file(READ ${SCRIPT} T)
    if(NOT T MATCHES "RAM +\\(rwx\\) *: ORIGIN = ([^,\n]+), LENGTH = ([^\n]+)")
        message(FATAL_ERROR "${SCRIPT}: no RAM line to split")
    endif()
    set(AT "(${CMAKE_MATCH_1})")
    set(ALL "(${CMAKE_MATCH_2})")
    string(REGEX REPLACE "FLASH +\\(rx\\) *: ORIGIN = [^\n]+" "FLASH (rx) : ORIGIN = ${AT}, LENGTH = ${ALL} / 4 * 3" T "${T}")
    string(REGEX REPLACE "RAM +\\(rwx\\) *: ORIGIN = [^\n]+" "RAM (rwx) : ORIGIN = ${AT} + ${ALL} / 4 * 3, LENGTH = ${ALL} / 4" T "${T}")
    file(WRITE ${SCRIPT} "${T}")
endfunction()
