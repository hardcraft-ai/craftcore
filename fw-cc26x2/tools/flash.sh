#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Writes a program to a CC26x2 LaunchPad through its own XDS110, checks it and starts it: see xds110.mjs, which needs the
# rest of this repository beside it.
#
#   sh flash.sh build/hello.hex PROBE        PROBE: the XDS110's serial number
exec "${NODE:-node}" "$(dirname "$0")/xds110.mjs" "$2" flash "$1"
