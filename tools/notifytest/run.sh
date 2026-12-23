#!/usr/bin/env bash
# Driver code that hands work between CPUs, built for the host and run with
# the other CPU stepping in at every point: tools/notifytest/run.sh
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
# the WDK's headers: empty, winstub.h comes first
for h in ntddk wdf ntstrsafe ndis wdfminiport ntddsd dot11wdi; do : >"$T/$h.h"; done
CC="gcc -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror"
CC="$CC -Wno-unused-function -Wno-unused-parameter -Wno-unused-value -Wno-multichar -Wno-missing-field-initializers -I$T"
B=../../drivers/net/bcmwlsdio
$CC -DBWL_WDI -o "$T/wdi" wdinotify.c $B/bwl_{data,sdio,chip}.c
"$T/wdi"
