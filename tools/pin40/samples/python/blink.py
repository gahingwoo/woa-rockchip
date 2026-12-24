# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026, Jiaxing Hu
"""Blink, read or list 40-pin header GPIO pins through Windows.Devices.Gpio.

Pin numbers are the Windows pin numbers in docs/dev/pin40.md (TaishanPi 3M:
Windows pin 0 is header pin 7), not header pin numbers.

  python blink.py --list
  python blink.py --pin 0 --count 10 --period-ms 500
  python blink.py --pin 3 --read
"""
import argparse
import sys
import time

NO_CONTROLLER = ("No GPIO controller for applications: turn on "
                 "'40-pin GPIO/I2C/SPI for apps' in the firmware setup.")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--list", action="store_true", help="list all pins")
    ap.add_argument("--pin", type=int, help="Windows pin number")
    ap.add_argument("--count", type=int, default=10, help="number of blinks")
    ap.add_argument("--period-ms", type=int, default=500, help="blink period")
    ap.add_argument("--read", action="store_true", help="read the pin once")
    args = ap.parse_args()
    if not args.list and args.pin is None:
        ap.error("give --list or --pin N")

    from winrt.windows.devices.gpio import (
        GpioController, GpioPinDriveMode, GpioPinValue, GpioSharingMode)

    ctl = GpioController.get_default()
    if ctl is None:
        sys.exit(NO_CONTROLLER)

    if args.list:
        print(f"GPIO pins for applications: {ctl.pin_count}")
        for i in range(ctl.pin_count):
            ok, pin, status = ctl.try_open_pin(i, GpioSharingMode.SHARED_READ_ONLY)
            if ok:
                print(f"{i:3}  {pin.read().name:5}  {pin.get_drive_mode().name}")
                pin.close()
            else:
                print(f"{i:3}  not available ({status.name})")
        return

    pin = ctl.open_pin(args.pin)
    try:
        if args.read:
            pin.set_drive_mode(GpioPinDriveMode.INPUT)
            print(f"pin {args.pin} reads {pin.read().name}")
            return
        pin.write(GpioPinValue.LOW)
        pin.set_drive_mode(GpioPinDriveMode.OUTPUT)
        half = args.period_ms / 2000.0
        for _ in range(args.count):
            pin.write(GpioPinValue.HIGH)
            time.sleep(half)
            pin.write(GpioPinValue.LOW)
            time.sleep(half)
        print(f"pin {args.pin} toggled {args.count} times")
    finally:
        # back to an input, so the pin does not keep driving what is wired to it
        pin.set_drive_mode(GpioPinDriveMode.INPUT)
        pin.close()


if __name__ == "__main__":
    main()
