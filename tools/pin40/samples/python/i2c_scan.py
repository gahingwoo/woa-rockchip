# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026, Jiaxing Hu
"""Scan a 40-pin header I2C bus through Windows.Devices.I2c.

Bus names are the ones in docs/dev/pin40.md (TaishanPi 3M: I2C7 on header
pins 3 and 5). The scan reads one byte from each address from 0x08 to 0x77.
Do not scan a bus with a device that acts on reads alone.

  python i2c_scan.py
  python i2c_scan.py --bus I2C7
"""
import argparse
import asyncio
import sys

NO_BUS = ("No I2C bus for applications: turn on "
          "'40-pin GPIO/I2C/SPI for apps' in the firmware setup.")


async def scan(bus):
    from winrt.windows.devices.enumeration import DeviceInformation
    from winrt.windows.devices.i2c import (
        I2cBusSpeed, I2cConnectionSettings, I2cDevice, I2cTransferStatus)

    # rhproxy gives its interfaces no display name, so a bus is found by
    # GetDeviceSelector(friendlyName), not by DeviceInformation.name.
    every = list(await DeviceInformation.find_all_async(I2cDevice.get_device_selector()))
    if not every:
        sys.exit(NO_BUS)
    names = {}
    for n in [f"I2C{i}" for i in range(10)]:
        sel = I2cDevice.get_device_selector(n)
        for d in await DeviceInformation.find_all_async(sel):
            names.setdefault(d.id, n)
    print("I2C buses: " + ", ".join(names.get(d.id, "(no name) " + d.id) for d in every))

    if bus:
        found = list(await DeviceInformation.find_all_async(I2cDevice.get_device_selector(bus)))
        if not found:
            sys.exit(f"No I2C bus named {bus}.")
        target = found[0]
    else:
        target = every[0]
    name = names.get(target.id, bus or target.id)

    print(f"scanning {name} at 100 kHz")
    answered = []
    for addr in range(0x08, 0x78):
        settings = I2cConnectionSettings(addr)
        settings.bus_speed = I2cBusSpeed.STANDARD_MODE
        dev = await I2cDevice.from_id_async(target.id, settings)
        if dev is None:
            sys.exit(f"Could not open {name} (in use by another program?)")
        try:
            buf = bytearray(1)
            if dev.read_partial(buf).status == I2cTransferStatus.FULL_TRANSFER:
                answered.append(f"0x{addr:02x}")
        finally:
            dev.close()
    print("answered: " + " ".join(answered) if answered else "nothing answered")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--bus", default="", help="bus name, e.g. I2C7 (default: the first bus)")
    args = ap.parse_args()
    asyncio.run(scan(args.bus))


if __name__ == "__main__":
    main()
