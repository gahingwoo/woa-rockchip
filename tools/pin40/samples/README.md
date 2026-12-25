# 40-pin header samples (Python, C++, .NET)

Turn on "40-pin GPIO/I2C/SPI for apps" in the firmware setup first. Pin numbers and bus names: `docs/dev/pin40.md` (TaishanPi 3M: Windows pin 0 = header pin 7, I2C7 on header pins 3/5).

**Warning: header pins are 3.3 V. Never connect 5 V to a signal pin.**

- Python: `pip install winrt-Windows.Devices.Gpio winrt-Windows.Devices.I2c winrt-Windows.Devices.Enumeration winrt-Windows.Foundation winrt-Windows.Foundation.Collections`
  - `python python\blink.py --list`
  - `python python\blink.py --pin 0 --count 10 --period-ms 500`
  - `python python\blink.py --pin 0 --read`
  - `python python\i2c_scan.py --bus I2C7`
- C++ (ARM64 Visual Studio command prompt, in `c\`): `cl /nologo /std:c++17 /EHsc /O2 blink.cpp /link WindowsApp.lib`, then `blink.exe 0 10 500`
- .NET 8 SDK (in `dotnet\Blink\`): `dotnet run -- 0 10 500`

The C++ and .NET arguments are pin, count, period in ms. Every sample leaves the pin as an input.
