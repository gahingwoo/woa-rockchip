# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026, Jiaxing Hu
"""Move a hobby servo: 50 Hz, pulse 1.0 to 2.0 ms.

Power the servo from its own 5 V supply and join the grounds.  Only the
signal wire goes to the header pin (3.3 V).  Never put 5 V on a header
signal pin."""
import argparse
import time

from rkpwm import Pwm, servo_duty

ap = argparse.ArgumentParser()
ap.add_argument("--pwm", default="0")
ap.add_argument("--angle", type=float, help="0 to 180; without it, sweep")
ap.add_argument("--min-ms", type=float, default=1.0)
ap.add_argument("--max-ms", type=float, default=2.0)
a = ap.parse_args()


def duty(angle):
    angle = max(0.0, min(180.0, angle))
    return servo_duty(a.min_ms + (a.max_ms - a.min_ms) * angle / 180.0)


with Pwm.open(int(a.pwm) if a.pwm.isdigit() else a.pwm) as p:
    p.set_frequency(50)
    p.set_duty(duty(90 if a.angle is None else a.angle))
    p.start()
    if a.angle is None:
        for angle in (0, 90, 180, 90, 0):
            p.set_duty(duty(angle))
            time.sleep(1)
    else:
        time.sleep(2)
