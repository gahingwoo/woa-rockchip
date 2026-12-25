# 40 针排针示例（Python、C++、.NET）

先在固件设置里打开 "40-pin GPIO/I2C/SPI for apps"。引脚编号和总线名见 `docs/dev/pin40.md`（泰山派 3M：Windows 引脚 0 = 排针第 7 脚，I2C7 在排针第 3/5 脚）。

**警告：排针信号为 3.3 V，切勿把 5 V 接到信号引脚。**

- Python：`pip install winrt-Windows.Devices.Gpio winrt-Windows.Devices.I2c winrt-Windows.Devices.Enumeration winrt-Windows.Foundation winrt-Windows.Foundation.Collections`
  - `python python\blink.py --list`
  - `python python\blink.py --pin 0 --count 10 --period-ms 500`
  - `python python\blink.py --pin 0 --read`
  - `python python\i2c_scan.py --bus I2C7`
- C++（ARM64 Visual Studio 命令行，在 `c\` 目录）：`cl /nologo /std:c++17 /EHsc /O2 blink.cpp /link WindowsApp.lib`，然后 `blink.exe 0 10 500`
- .NET 8 SDK（在 `dotnet\Blink\` 目录）：`dotnet run -- 0 10 500`

C++ 和 .NET 的参数依次为引脚、次数、周期（毫秒）。所有示例结束时都把引脚恢复为输入。
