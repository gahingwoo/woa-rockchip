#!/usr/bin/env python3
"""boot-measure: read a run's output, and compare two folders of runs.

compare.py BEFORE_DIR AFTER_DIR
compare.py --take RAW OUT PORT_CLOSED_SECONDS|null   (used by boot-measure.sh)

Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
SPDX-License-Identifier: GPL-2.0-only
"""
import glob
import json
import os
import statistics
import sys


def take(raw, out, closed):
    with open(raw, encoding="utf-8-sig", errors="replace") as f:
        text = f.read()
    start = text.find("{")
    if start < 0:
        sys.exit(f"no JSON in {raw}")
    run = json.JSONDecoder().raw_decode(text[start:])[0]
    run["portClosedSeconds"] = None if closed == "null" else int(closed)
    with open(out, "w", encoding="utf-8") as f:
        json.dump(run, f, indent=1, ensure_ascii=False)
    m, p = run.get("memoryMB") or {}, run.get("phases") or {}
    print(f"{out}: lsass {p.get('lsass')} s, explorer {p.get('explorer')} s, "
          f"in use {m.get('inUse')} MB, available {m.get('available')} MB, {run.get('processes')} processes"
          + ("  LATE: not taken at the third minute" if run.get("late") else ""))


def numbers(run):
    """The comparable numbers of one run, in table order."""
    out = {}

    def put(name, value):
        if isinstance(value, (int, float)) and not isinstance(value, bool):
            out[name] = float(value)

    put("port 22 closed, s", run.get("portClosedSeconds"))
    if run.get("firmwareMs") is not None:
        put("firmware, s", run["firmwareMs"] / 1000)
    for k, v in (run.get("phases") or {}).items():
        put(f"kernel to {k}, s", v)
    for k, v in (run.get("event100") or {}).items():
        if k == "BootNumStartupApps":
            put(k, v)
        elif v is not None:
            put(f"{k}, s", v / 1000)
    for k, v in (run.get("memoryMB") or {}).items():
        put(f"memory {k}, MB", v)
    for k in ("processes", "svchosts", "catalogs", "oemDrivers", "btPatchramMs"):
        put(k, run.get(k))
    return out


def load(folder):
    runs = []
    for name in sorted(glob.glob(os.path.join(folder, "*.json"))):
        with open(name, encoding="utf-8") as f:
            run = json.load(f)
        if run.get("late"):
            print(f"left out, not taken at the third minute: {name}")
            continue
        runs.append(run)
    if not runs:
        sys.exit(f"no usable run in {folder}")
    return runs


def compare(before, after):
    a, b = load(before), load(after)
    na, nb = [numbers(r) for r in a], [numbers(r) for r in b]
    keys = list(dict.fromkeys(k for r in na + nb for k in r))
    print(f"{len(a)} run(s) before, {len(b)} after; medians, and the range of all runs")
    print(f"{'':34} {'before':>24} {'after':>24} {'change':>9}")
    for k in keys:
        va, vb = [r[k] for r in na if k in r], [r[k] for r in nb if k in r]

        def cell(v):
            if not v:
                return "-"
            return f"{statistics.median(v):.1f} ({min(v):.1f}..{max(v):.1f})"

        change = f"{statistics.median(vb) - statistics.median(va):+.1f}" if va and vb else ""
        # outside each other's range: more than the spread of the runs
        apart = va and vb and min(len(va), len(vb)) > 1 and (max(vb) < min(va) or min(vb) > max(va))
        print(f"{k:34} {cell(va):>24} {cell(vb):>24} {change:>9}{' *' if apart else ''}")
    print("* the two ranges do not overlap")
    for k in ("board", "firmware", "windows", "kernelDebug", "svcSplitKB"):
        x, y = a[-1].get(k), b[-1].get(k)
        if x != y:
            print(f"differs: {k}: {x} -> {y}")


if __name__ == "__main__":
    if len(sys.argv) == 5 and sys.argv[1] == "--take":
        take(*sys.argv[2:])
    elif len(sys.argv) == 3 and not sys.argv[1].startswith("-"):
        compare(*sys.argv[1:])
    else:
        sys.exit(__doc__)
