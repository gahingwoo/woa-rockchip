// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026, Jiaxing Hu
//
// Blink a 40-pin header GPIO pin. Uses Windows.Devices.Gpio directly
// (through the windows target framework), no NuGet package needed.
// Run:  dotnet run -- [pin] [count] [period-ms]      (defaults: 0 10 500)
// The pin number is the Windows pin number in docs/dev/pin40.md.

using System;
using System.Threading;
using Windows.Devices.Gpio;

int pinNumber = args.Length > 0 ? int.Parse(args[0]) : 0;
int count = args.Length > 1 ? int.Parse(args[1]) : 10;
int periodMs = args.Length > 2 ? int.Parse(args[2]) : 500;

GpioController? ctl = GpioController.GetDefault();
if (ctl is null)
{
    Console.Error.WriteLine("No GPIO controller for applications: turn on " +
                            "'40-pin GPIO/I2C/SPI for apps' in the firmware setup.");
    return 1;
}

GpioPin pin = ctl.OpenPin(pinNumber);
try
{
    pin.Write(GpioPinValue.Low);
    pin.SetDriveMode(GpioPinDriveMode.Output);
    for (int i = 0; i < count; i++)
    {
        pin.Write(GpioPinValue.High);
        Thread.Sleep(periodMs / 2);
        pin.Write(GpioPinValue.Low);
        Thread.Sleep(periodMs / 2);
    }
    Console.WriteLine($"pin {pinNumber} toggled {count} times");
}
finally
{
    // back to an input, so the pin does not keep driving what is wired to it
    pin.SetDriveMode(GpioPinDriveMode.Input);
    pin.Dispose();
}
return 0;
