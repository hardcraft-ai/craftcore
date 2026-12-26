#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Starts the chip again through the board's J-Link: sh reset.sh PROBE core|pin
exec "${NODE:-node}" "$(dirname "$0")/jlink.mjs" "$1" reset "$2"
