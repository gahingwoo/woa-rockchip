#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Builds and runs mshcbusytest in a temporary folder.
set -e
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"$here/extract.sh" "$here/../../drivers/sd/dwcmshc/dwcmshc.cpp" \
    MshcIsDataBusy MshcWaitDataIdle MshcCompleteRequestAfterBusy \
    MshcCompleteRequestBusyWorker > "$tmp/functions.inc"
gcc -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined \
    -fno-sanitize-recover=all -I"$tmp" -o "$tmp/mshcbusytest" "$here/main.c"
"$tmp/mshcbusytest"
