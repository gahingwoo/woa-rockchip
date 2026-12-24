#!/usr/bin/env bash
#
# Every check that needs neither Windows nor a board.
#
#   tools/checks/run.sh             all of them, about half a minute
#   tools/checks/run.sh inf script  those whose name has one of the words
#
# Needs bash, python3 and gcc. The same script runs for every push and pull
# request (.github/workflows/quick-checks.yml).
#
# SPDX-License-Identifier: GPL-2.0-only
#
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.." || exit 1
export PYTHONDONTWRITEBYTECODE=1
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
WORDS=("$@")
names=() results=() times=() failed=0

run() {     # name, command...
    local name="$1" start result=ok w hit=0
    shift
    for w in ${WORDS[@]+"${WORDS[@]}"}; do [[ "$name" == *"$w"* ]] && hit=1; done
    [ "${#WORDS[@]}" -eq 0 ] || [ "$hit" = 1 ] || return 0
    start=$(date +%s%N)
    "$@" >"$OUT/log" 2>&1 || { result=FAIL; failed=1; }
    names+=("$name") results+=("$result")
    times+=("$(( ($(date +%s%N) - start) / 1000000 ))")
    echo "== $name: $result"
    if [ "$result" = FAIL ]; then
        tail -n 200 "$OUT/log"
        echo "   again: tools/checks/run.sh $name"
    else
        grep -E '^known:' "$OUT/log"
    fi
    return 0
}

host() {    # program, sources...: build with the sanitizers, run
    local exe="$OUT/$1"
    shift
    gcc -std=c11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror -o "$exe" "$@" && "$exe"
}

hostcpp() { # as host, C++
    local exe="$OUT/$1"
    shift
    g++ -std=c++14 -g -O2 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror -o "$exe" "$@" && "$exe"
}

both() { python3 "$1" --selftest && python3 "$@"; }

precheck() { # woa-precheck with the sanitizers, against the trees its test makes
    gcc -std=c11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
        -o "$OUT/woa-precheck" tools/woa-deploy/precheck/woa-precheck.c &&
    python3 tools/woa-deploy/precheck/test_precheck.py "$OUT/woa-precheck"
}

K="--known tools/checks/known.txt"
# shellcheck disable=SC2086
{
run precheck      precheck
run inf-files     both tools/checks/inf.py $K drivers
run inf-boards    both tools/checks/inf.py --boards tools/rk3576-drivers/drivers.tsv tools/rk3576-drivers/board-ids.tsv drivers
run scripts       both tools/checks/scripts.py $K tools drivers .github
run interrupts    both tools/checks/isr.py $K drivers
run paged-code    both tools/checks/pagedcode.py $K --each drivers
run wificx-sizes  both tools/checks/cxstruct.py $K drivers
}
run structure     bash .github/scripts/check-structure.sh
run sd-miniport   python3 .github/scripts/check-sdport-miniport.py
run status-table  python3 -I tools/status-table.py --check
run package-lists python3 -I tools/rk3576-drivers/test_assemble.py
run saradc-logic  host saradc drivers/adc/rk3xsaradc/test/saradc_logic_test.c drivers/adc/rk3xsaradc/saradc_logic.c
run touch-lifts   make -s -C drivers/input/test run O="$OUT/touch"
run usbc-pd       make -s -C drivers/usb/rkusbcpd/test run
run usb-ohci      make -s -C drivers/usb/rkohci/test run
run sd-dma        host idmactest tools/idmactest/main.c
run sd-busy       tools/mshcbusytest/run.sh
run soc-tables    host socidtest tools/socidtest/main.c
run eqos-dma      host eqosdmatest tools/eqosdmatest/main.c
run wdi-notify    bash tools/notifytest/run.sh
run wificx-zeros  hostcpp cxpadtest tools/cxpadtest/main.cpp

{
    echo
    echo "| test | result | seconds |"
    echo "| --- | --- | --- |"
    for i in "${!names[@]}"; do
        printf '| %s | %s | %d.%d |\n' "${names[$i]}" "${results[$i]}" "$((times[i] / 1000))" "$((times[i] % 1000 / 100))"
    done
} | tee -a "${GITHUB_STEP_SUMMARY:-/dev/null}"
[ "${#names[@]}" -gt 0 ] || { echo "no test of that name"; exit 1; }
exit "$failed"
