// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026, Jiaxing Hu
//
// Blink a 40-pin header GPIO pin through Windows.Devices.Gpio (C++/WinRT).
// Build, in an ARM64 "Developer Command Prompt for VS":
//   cl /nologo /std:c++17 /EHsc /O2 blink.cpp /link WindowsApp.lib
// Run:  blink.exe [pin] [count] [period-ms]      (defaults: 0 10 500)
// The pin number is the Windows pin number in docs/dev/pin40.md.

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Devices.Gpio.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace winrt;
using namespace winrt::Windows::Devices::Gpio;

int main(int argc, char **argv)
{
    int pinNumber = argc > 1 ? atoi(argv[1]) : 0;
    int count = argc > 2 ? atoi(argv[2]) : 10;
    int periodMs = argc > 3 ? atoi(argv[3]) : 500;

    init_apartment();
    try {
        GpioController ctl = GpioController::GetDefault();
        if (!ctl) {
            fprintf(stderr, "No GPIO controller for applications: turn on "
                            "'40-pin GPIO/I2C/SPI for apps' in the firmware setup.\n");
            return 1;
        }
        GpioPin pin = ctl.OpenPin(pinNumber);
        auto half = std::chrono::milliseconds(periodMs / 2);
        try {
            pin.Write(GpioPinValue::Low);
            pin.SetDriveMode(GpioPinDriveMode::Output);
            for (int i = 0; i < count; i++) {
                pin.Write(GpioPinValue::High);
                std::this_thread::sleep_for(half);
                pin.Write(GpioPinValue::Low);
                std::this_thread::sleep_for(half);
            }
        } catch (...) {
            pin.SetDriveMode(GpioPinDriveMode::Input);
            pin.Close();
            throw;
        }
        // back to an input, so the pin does not keep driving what is wired to it
        pin.SetDriveMode(GpioPinDriveMode::Input);
        pin.Close();
        printf("pin %d toggled %d times\n", pinNumber, count);
    } catch (hresult_error const &e) {
        fprintf(stderr, "error 0x%08x: %ls\n", static_cast<unsigned>(e.code()), e.message().c_str());
        return 1;
    }
    return 0;
}
