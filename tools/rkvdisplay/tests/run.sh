#!/usr/bin/env bash
# run.sh - host test of the virtual display: timings, EDID, policy. With
# edid-decode installed, every EDID is checked against the standard too.
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
d=../../../drivers/video/rkvdisplay
for x in '' '-fsanitize=address,undefined'; do
    # shellcheck disable=SC2086
    gcc -std=c11 -O1 -Wall -Wextra -Werror $x -o "$out/host" host.c "$d/modes.c"
    "$out/host" "$out"
done
if command -v edid-decode >/dev/null; then
    for f in "$out"/*.bin; do
        edid-decode --check "$f" >"$out/log" 2>&1 || { cat "$out/log"; exit 1; }
        echo "edid-decode ok: $(basename "$f" .bin)"
    done
else
    echo 'edid-decode not installed: EDID not checked against the standard'
fi
