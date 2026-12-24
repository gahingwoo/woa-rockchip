#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026, Jiaxing Hu
"""Checks tools/pin40/pins/*.json.  With --asl FILE (the board's
Pin40RhProxy.asl from the firmware) and --board NAME it also checks that
the GPIO order in the data is the order of the firmware's table."""
import argparse, glob, json, os, re, sys

USES = {"gpio", "uart", "i2c", "spi", "pwm", "reserved", "power", "ground", "nc", "adc"}
SOC = re.compile(r"^GPIO[0-4]_[A-D][0-7]$")
errors = []

def err(f, msg):
    errors.append("%s: %s" % (os.path.basename(f), msg))

def check(f):
    d = json.load(open(f))
    if d.get("board") != os.path.basename(f)[:-5]:
        err(f, "board does not match the file name")
    seen, socs, wpins = set(), set(), {}
    for p in d["pins"]:
        h = p.get("header")
        if not isinstance(h, int) or not 1 <= h <= 40:
            err(f, "header pin %r out of 1..40" % h)
        if h in seen:
            err(f, "header pin %s twice" % h)
        seen.add(h)
        use = p.get("use")
        if use not in USES:
            err(f, "pin %s: use %r" % (h, use))
        s = p.get("soc")
        if use in ("gpio", "uart", "i2c", "spi"):
            if not s or not SOC.match(s):
                err(f, "pin %s: SoC pin %r" % (h, s))
        if s:
            if s in socs:
                err(f, "SoC pin %s twice" % s)
            socs.add(s)
        if use in ("uart", "i2c", "spi", "pwm") and not (p.get("bus") and p.get("signal")):
            err(f, "pin %s: bus or signal missing" % h)
        if "windows_pin" in p and use != "gpio":
            err(f, "pin %s: only a gpio pin has windows_pin" % h)
        if "windows_pin_uart_off" in p and use != "uart":
            err(f, "pin %s: windows_pin_uart_off on a non UART pin" % h)
        if use == "gpio" and d.get("firmware") and "windows_pin" not in p:
            err(f, "pin %s: gpio without windows_pin" % h)
        for k in ("windows_pin", "windows_pin_uart_off"):
            if k in p:
                if p[k] in wpins:
                    err(f, "Windows pin %s twice" % p[k])
                wpins[p[k]] = p
    if wpins and sorted(wpins) != list(range(len(wpins))):
        err(f, "Windows pins are not 0..%d without gaps" % (len(wpins) - 1))
    g = [n for n, p in wpins.items() if p["use"] == "gpio"]
    u = [n for n, p in wpins.items() if p["use"] == "uart"]
    if g and u and max(g) > min(u):
        err(f, "UART pins must come after all GPIO pins")
    if d.get("complete", True) and len(seen) != 40:
        err(f, "%d of 40 pins listed and not marked complete: false" % len(seen))
    return d, wpins

def check_asl(f, wpins, asl):
    t = open(asl).read()
    got = re.findall(r'RHPX_GPIO \("\\\\_SB\.GPI(\d)", GPIO_PIN_P([A-D])(\d)\)', t)
    got = ["GPIO%s_%s%s" % x for x in got]
    want = [wpins[n]["soc"] for n in sorted(wpins)]
    if got != want:
        err(f, "GPIO order differs from %s:\n  data %s\n  asl  %s" % (asl, want, got))

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--asl")
    ap.add_argument("--board")
    a = ap.parse_args()
    here = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "pins")
    files = sorted(glob.glob(os.path.join(here, "*.json")))
    if not files:
        errors.append("no pin files")
    for f in files:
        d, wpins = check(f)
        if a.asl and d["board"] == a.board:
            check_asl(f, wpins, a.asl)
    for e in errors:
        print("FAIL", e)
    print("%d file(s), %d error(s)" % (len(files), len(errors)))
    return 1 if errors else 0

if __name__ == "__main__":
    sys.exit(main())
