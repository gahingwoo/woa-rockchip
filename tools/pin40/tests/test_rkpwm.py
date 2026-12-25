#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026, Jiaxing Hu
"""Arithmetic of samples/python/rkpwm.py; runs on any system."""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "samples", "python"))
import rkpwm as r

# CTL_CODE = device << 16 | access << 14 | function << 2 | method
assert r.IOCTL_GET_INFO == 0x00040000
assert r.IOCTL_GET_ACTUAL_PERIOD == 0x00040004
assert r.IOCTL_SET_DESIRED_PERIOD == 0x00048008   # 0x40000 + 0x8000 + 2*4
assert r.IOCTL_PIN_SET_DUTY == 0x00048194         # 101*4 = 0x194
assert r.IOCTL_PIN_START == 0x000481A3            # 104*4 = 0x1A0, + 3
assert r.IOCTL_PIN_STOP == 0x000481A7
assert r.hz_to_period_ps(1000) == 10**9
assert r.hz_to_period_ps(50) == 2 * 10**10
assert r.fraction_to_percentage(0.0) == 0
assert r.fraction_to_percentage(1.0) == 2**64 - 1
assert abs(r.fraction_to_percentage(0.25) - (2**64 - 1) // 4) < 2**12
assert abs(r.servo_duty(1.5) - 0.075) < 1e-12
for bad in (lambda: r.hz_to_period_ps(0), lambda: r.fraction_to_percentage(1.1),
            lambda: r.fraction_to_percentage(-0.1), lambda: r.servo_duty(25)):
    try:
        bad()
    except ValueError:
        continue
    raise AssertionError("no ValueError")
print("ok")
