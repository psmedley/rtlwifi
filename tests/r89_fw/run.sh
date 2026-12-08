#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
cc -O2 -Wall -Wextra -Werror "$DIR/test_r89_fw.c" -o "$DIR/test_r89_fw"
"$DIR/test_r89_fw" "$DIR/../../bin/firmware/RTL8852AE.FW"
rm -f "$DIR/test_r89_fw"
