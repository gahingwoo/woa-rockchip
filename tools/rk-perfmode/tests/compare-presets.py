#!/usr/bin/env python3
"""The CPU presets in perfmode.c are those of tools/perf-sched: same settings,
same GUIDs, same numbers.

Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
SPDX-License-Identifier: GPL-2.0-only
"""
import pathlib
import re
import sys

here = pathlib.Path(__file__).resolve().parent.parent
sched = here.parent / "perf-sched"
MODES = ("performance", "balanced", "quiet")

common = (sched / "perf-common.ps1").read_text()
guids = dict(re.findall(r"^\s+(\w+)\s+= '([0-9a-f-]{36})'", common, re.M))

script = (sched / "perf-preset.ps1").read_text()
body = re.search(r"^\$presets = @\{\n(.*?)^\}", script, re.M | re.S).group(1)
want = {}
for m in MODES:
    block = re.search(r"^    %s = @\{\n(.*?)^    \}" % m, body, re.M | re.S).group(1)
    block = re.sub(r"#.*", "", block)
    want[m] = {k: int(v) for k, v in re.findall(r"(\w+) = (\d+)", block)}

have = {m: {} for m in MODES}
rows = re.search(r"CpuItems\[\] = \{(.*?)\n\};", (here / "perfmode.c").read_text(), re.S).group(1)
bad = []
for name, guid, *vals in re.findall(
        r'\{ L"(\w+)",\s+L"([0-9a-f-]{36})", \{ (\w+),\s+(\w+),\s+(\w+) \} \}', rows):
    if guids.get(name) != guid:
        bad.append(f"{name}: {guid}, perf-common.ps1 has {guids.get(name)}")
    for m, v in zip(MODES, vals):
        if v != "K":
            have[m][name] = int(v)
for m in MODES:
    if not want[m]:
        bad.append(f"no {m} preset found in perf-preset.ps1")
    for name in sorted(set(want[m]) | set(have[m])):
        if want[m].get(name) != have[m].get(name):
            bad.append(f"{m} {name}: perfmode.c {have[m].get(name)}, perf-preset.ps1 {want[m].get(name)}")
print("\n".join(bad) or "perfmode.c and perf-preset.ps1 agree: " +
      ", ".join(f"{m} {len(want[m])}" for m in MODES))
sys.exit(bool(bad))
