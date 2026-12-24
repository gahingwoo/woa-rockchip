# Use the 40-pin header from your own program

English | [简体中文](pin40.zh-CN.md)

Blink an LED, read a sensor, talk to a module: GPIO, I2C, SPI and UART on
the 40-pin header, from Windows. This page uses the JLCLab (LCKFB)
TaishanPi 3M. For the CM5-IO and the ROCK 4D the steps are the same; their
pin tables are in [dev/pin40.md](dev/pin40.md#pin-maps).

> [!WARNING]
> - Every signal pin on the header is 3.3 V. 5 V on a signal pin destroys the SoC.
> - Pins 2 and 4 are 5 V power and sit right next to signal pins. Count twice.
> - A GPIO pin gives only a few mA. Always put a resistor (330 ohm to 1 kohm) in series with an LED.
> - Wire with the board powered off.

## 1. Turn it on

1. Restart and enter the firmware Setup, then open **ACPI / Device Tree**.
2. Turn on **40-pin GPIO/I2C/SPI for apps (experimental)**. Turn on
   **40-pin UART (experimental)** too if you want serial ports.
3. Save and restart.

The drivers come with the normal [driver install](INSTALL.md). To check,
open Device Manager, System devices: **Resource Hub proxy device** should be
there and started.

## 2. First program: blink an LED

Wire header pin 7, a resistor, the LED (long leg towards pin 7), then
header pin 9 (GND). Header pin 7 is Windows pin 0.

Get [tools/pin40](../tools/pin40) and run, in that folder:

```
powershell -ExecutionPolicy Bypass -File gpio-blink.ps1 -List
powershell -ExecutionPolicy Bypass -File gpio-blink.ps1 -Pin 0 -Count 10 -PeriodMs 500
```

The first line lists the pins, the second blinks the LED ten times. Use
`powershell.exe` (Windows PowerShell 5.1), not PowerShell 7.

Python, C++ and .NET samples are in
[tools/pin40/samples](../tools/pin40/samples). In your own code, pass the
Windows pin number to `GpioController.OpenPin` (`Windows.Devices.Gpio`).

## 3. Find an I2C device

Wire the module: SDA to pin 3, SCL to pin 5, GND to pin 9, and power it from
3.3 V (never 5 V pull-ups). Pins 3 and 5 are bus `I2C7`.

```
powershell -ExecutionPolicy Bypass -File i2c-scan.ps1 -Bus I2C7
```

The address of your module shows up in the list.

## TaishanPi 3M pins

| Header pin | Windows | | Header pin | Windows |
|---|---|---|---|---|
| 3, 5 | `I2C7` SDA, SCL | | 22 | pin 7 |
| 7 | pin 0 | | 27, 28 | `I2C8` SDA, SCL |
| 8, 10 | `UART4` TX, RX | | 29 | pin 8 |
| 11 | pin 1 | | 31 | pin 9 |
| 12 | pin 2 | | 32 | pin 10 |
| 13 | pin 3 | | 33 | pin 11 |
| 15 | pin 4 | | 35 | pin 12 |
| 16 | pin 5 | | 36 | pin 13 |
| 18 | pin 6 | | 37, 40 | `UART8` TX, RX |
| 19, 21, 23 | `SPI1` MOSI, MISO, SCLK | | 38 | pin 14 |
| 24, 26 | `SPI1` CS0, CS1 | | | |

With "40-pin UART" off, pins 8, 10, 37 and 40 are Windows pins 15, 16, 17
and 18 instead. Pins not listed are power, ground or not usable.

## SPI and UART

- SPI: bus `SPI1`, chip selects 0 and 1. Details in [dev/pin40.md](dev/pin40.md#limits).
- UART: `UART4` and `UART8` appear as COM ports. Details in [dev/pin40.md](dev/pin40.md#use).

## What does not work yet

- PWM: see [dev/pin40-pwm.md](dev/pin40-pwm.md).
- Changing a pin's function while Windows runs. It is fixed by the two Setup options.
- Pull-ups and pull-downs from a program. Add your own resistor if you need one.
- TaishanPi 4M and TaishanPi 1M.

The TaishanPi 4M has no 40-pin header. PWM (pins 22 and 36 of the 3M, driver rk3xpwm) is in work: [dev/pin40-pwm.md](dev/pin40-pwm.md); with that firmware the Windows pin numbers after 6 move up, see `tools/pin40/pins/tspi3m.json`.
