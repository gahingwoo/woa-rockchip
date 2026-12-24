# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026, Jiaxing Hu
"""Fade an LED.  TaishanPi 3M: header pin 36 (PWM2_CH7) or 22 (PWM2_CH6),
through a 330 ohm to 1 kohm resistor to the LED, LED to GND (pin 39)."""
import argparse
import time

from rkpwm import Pwm

ap = argparse.ArgumentParser()
ap.add_argument("--pwm", default="0", help="index or part of the name")
ap.add_argument("--hz", type=float, default=1000)
ap.add_argument("--seconds", type=float, default=10)
a = ap.parse_args()

with Pwm.open(int(a.pwm) if a.pwm.isdigit() else a.pwm) as p:
    print("frequency %.1f Hz" % p.set_frequency(a.hz))
    p.set_duty(0.0)
    p.start()
    end = time.time() + a.seconds
    while time.time() < end:
        for step in list(range(0, 101, 2)) + list(range(100, -1, -2)):
            p.set_duty(step / 100.0)
            time.sleep(0.01)
