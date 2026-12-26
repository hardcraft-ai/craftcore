#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Starts the chip again by its reset pin, through the board's XDS110: sh reset.sh PROBE pin
exec "${NODE:-node}" "$(dirname "$0")/xds110.mjs" "$1" reset "$2"
