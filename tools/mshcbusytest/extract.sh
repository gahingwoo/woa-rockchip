#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Prints the functions of dwcmshc.cpp that main.c tests, as they stand there.
# usage: extract.sh <dwcmshc.cpp> <name>...
set -e
src=$1
shift
for f in "$@"; do
    awk -v name="$f" '
        { sub(/\r$/, "") }
        !on && $0 == name "(" { on = 1; print prev }
        on { print }
        on && $0 == "}" { found = 1; exit }
        { prev = $0 }
        END { if (!found) { print "#error \"" name " not found\""; exit 1 } }
    ' "$src"
done
