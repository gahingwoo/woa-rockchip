# 在自己的程序里使用 40 针排针

[English](pin40.md) | 简体中文

点亮 LED、读传感器、连接模块：在 Windows 下使用 40 针排针上的 GPIO、I2C、
SPI 和 UART。本页以嘉立创（立创开发板）泰山派 3M 为例。CM5-IO 和 ROCK 4D
的步骤相同，引脚表见 [dev/pin40.md](dev/pin40.zh-CN.md#引脚表)。

> [!WARNING]
> - 排针上所有信号引脚都是 3.3 V。信号引脚接到 5 V 会烧毁主芯片。
> - 第 2、4 脚是 5 V 电源，紧挨着信号引脚，接线前请数两遍。
> - 一个 GPIO 引脚只能提供几 mA 电流。接 LED 时一定要串联电阻（330 欧到 1 千欧）。
> - 接线时请先断电。

## 1. 打开功能

1. 重启并进入固件 Setup，打开 **ACPI / Device Tree**。
2. 打开 **40-pin GPIO/I2C/SPI for apps (experimental)**。需要串口的话，
   再打开 **40-pin UART (experimental)**。
3. 保存并重启。

驱动随正常的[驱动安装](INSTALL.zh-CN.md)一起装好。检查方法：打开设备管理器，
在"系统设备"里应能看到 **Resource Hub proxy device**，并且已启动。

## 2. 第一个程序：让 LED 闪烁

接线：排针第 7 脚，电阻，LED（长脚朝第 7 脚），再到排针第 9 脚（GND）。
排针第 7 脚就是 Windows 的 0 号引脚。

下载 [tools/pin40](../tools/pin40)，在该目录下运行：

```
powershell -ExecutionPolicy Bypass -File gpio-blink.ps1 -List
powershell -ExecutionPolicy Bypass -File gpio-blink.ps1 -Pin 0 -Count 10 -PeriodMs 500
```

第一行列出所有引脚，第二行让 LED 闪 10 次。请用 `powershell.exe`
（Windows PowerShell 5.1），不要用 PowerShell 7。

Python、C++ 和 .NET 示例在 [tools/pin40/samples](../tools/pin40/samples)。
自己写代码时，把 Windows 引脚号传给 `GpioController.OpenPin`
（`Windows.Devices.Gpio`）。

## 3. 扫描 I2C 设备

模块接线：SDA 接第 3 脚，SCL 接第 5 脚，GND 接第 9 脚，模块用 3.3 V 供电
（上拉不能接 5 V）。第 3、5 脚对应总线 `I2C7`。

```
powershell -ExecutionPolicy Bypass -File i2c-scan.ps1 -Bus I2C7
```

输出的列表里会出现模块的地址。

## 泰山派 3M 引脚表

| 排针引脚 | Windows | | 排针引脚 | Windows |
|---|---|---|---|---|
| 3、5 | `I2C7` SDA、SCL | | 22 | 引脚 7 |
| 7 | 引脚 0 | | 27、28 | `I2C8` SDA、SCL |
| 8、10 | `UART4` TX、RX | | 29 | 引脚 8 |
| 11 | 引脚 1 | | 31 | 引脚 9 |
| 12 | 引脚 2 | | 32 | 引脚 10 |
| 13 | 引脚 3 | | 33 | 引脚 11 |
| 15 | 引脚 4 | | 35 | 引脚 12 |
| 16 | 引脚 5 | | 36 | 引脚 13 |
| 18 | 引脚 6 | | 37、40 | `UART8` TX、RX |
| 19、21、23 | `SPI1` MOSI、MISO、SCLK | | 38 | 引脚 14 |
| 24、26 | `SPI1` CS0、CS1 | | | |

关闭"40-pin UART"时，第 8、10、37、40 脚分别是 Windows 引脚 15、16、17、18。
表里没有的引脚是电源、地或不可用。

## SPI 和 UART

- SPI：总线 `SPI1`，片选 0 和 1。详见 [dev/pin40.md](dev/pin40.zh-CN.md#限制)。
- UART：`UART4` 和 `UART8` 会显示为 COM 口。详见 [dev/pin40.md](dev/pin40.zh-CN.md#使用)。

## 目前还不支持

- PWM：见 [dev/pin40-pwm.md](dev/pin40-pwm.md)。
- 在 Windows 运行时切换引脚功能。功能由 Setup 里的两个选项决定。
- 在程序里设置上拉或下拉。需要的话请自己外接电阻。
- 泰山派 4M 和泰山派 1M。

泰山派 4M 没有 40 针排针。PWM（3M 的 22、36 脚，驱动 rk3xpwm）正在做：[pin40-pwm](dev/pin40-pwm.zh-CN.md)；用带 PWM 的固件时，6 号以后的 Windows 引脚号会前移，见 `tools/pin40/pins/tspi3m.json`。
