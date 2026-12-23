#!/bin/bash
# boot-measure.sh - start time by phase and memory after three minutes of a
# board running Windows, over SSH, before and after a change.
#
#   boot-measure.sh USER@HOST DIR            measure the start the board is in
#   boot-measure.sh -r N USER@HOST DIR       restart it N times, measure each
#   boot-measure.sh -c DIR_BEFORE DIR_AFTER  compare the medians of two folders
#
# DIR gets one JSON file per run. The board needs the OpenSSH server, a key
# and an administrator account; automatic sign-in, or the sign-in phases stay
# empty. -r restarts the board: nobody should be working on it.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only
set -u
here=$(cd "$(dirname "$0")" && pwd)
usage() { sed -n '2,13s/^# \{0,1\}//p' "$0"; exit 2; }

if [ "${1:-}" = -c ]; then
    [ $# = 3 ] || usage
    exec python3 "$here/compare.py" "$2" "$3"
fi
runs=0
if [ "${1:-}" = -r ]; then
    runs=${2:-}
    case $runs in ''|*[!0-9]*|0) usage;; esac
    shift 2
fi
[ $# = 2 ] || usage
target=$1 dir=$2
case $target in -*|'') usage;; esac
host=${target#*@}
ssh_=(ssh -o BatchMode=yes -o ConnectTimeout=10 -o ServerAliveInterval=15 -o ServerAliveCountMax=8)
mkdir -p "$dir" || exit 1

port_open() { timeout 3 bash -c 'exec 3<>"/dev/tcp/$1/22"' _ "$host" 2>/dev/null; }
now() { date +%s; }
# wait_port up|down SECONDS
wait_port() {
    local end=$(($(now) + $2))
    while [ "$(now)" -lt "$end" ]; do
        if port_open; then [ "$1" = up ] && return 0; else [ "$1" = down ] && return 0; fi
        sleep 1
    done
    return 1
}
# measure OUTFILE DOWN_TO_UP_SECONDS|null
measure() {
    # The file goes over stdin: nothing is left on the board.
    if ! "${ssh_[@]}" "$target" "powershell -NoProfile -ExecutionPolicy Bypass -EncodedCommand $loader" \
            < "$here/boot-measure.ps1" > "$1.raw"; then
        echo "the measurement failed: $1.raw" >&2; return 1
    fi
    python3 "$here/compare.py" --take "$1.raw" "$1" "$2" && rm -f "$1.raw"
}
loader=$(printf '%s' '$s = [Console]::In.ReadToEnd(); & ([scriptblock]::Create($s))' | iconv -t UTF-16LE | base64 -w0)

if [ "$runs" = 0 ]; then
    measure "$dir/$(date +%Y%m%d-%H%M%S).json" null
    exit
fi
for ((i = 1; i <= runs; i++)); do
    echo "run $i of $runs: restarting $host"
    "${ssh_[@]}" "$target" 'shutdown /r /t 0 /d p:0:0' || { echo 'could not ask for the restart' >&2; exit 1; }
    wait_port down 180 || { echo 'port 22 never closed: did it restart?' >&2; exit 1; }
    t0=$(now)
    wait_port up 600 || { echo 'port 22 not open 10 minutes after the restart' >&2; exit 1; }
    up=$(($(now) - t0))
    echo "  port 22 closed for $up s; now waiting for the third minute"
    sleep 5
    measure "$dir/$(date +%Y%m%d-%H%M%S).json" "$up" || exit 1
done
