# The 40-pin header from Windows

English | [简体中文](pin40.zh-CN.md)

The 40-pin header's UARTs as COM ports, and its GPIO pins, I2C buses, SPI
bus and PWM pins for applications (`Windows.Devices.Gpio`, `.I2c`, `.Spi`,
`.Pwm`). The TaishanPi 4M has no 40-pin header.

| | TaishanPi 3M, CM5-IO, ROCK 4D | TaishanPi 1M |
|---|---|---|
| UART, GPIO, I2C, SPI | board-tested | CI only |
| PWM | CI only | CI only |

## What it takes

| Part | Where | Notes |
|---|---|---|
| Setup option "40-pin UART (experimental)" | edk2-rk3576 | off by default. Switches the header's UART TX/RX pins to their UARTs, clocks them at 24 MHz and installs an SSDT with one `RKCP3006` device per UART |
| Setup option "40-pin GPIO/I2C/SPI for apps (experimental)" | edk2-rk3576 | off by default. Switches the header's I2C and SPI pins to those buses and installs an SSDT with `\_SB.RHPX` (`MSFT8000`) |
| Setup option "40-pin PWM (experimental)" | the same | off by default. Switches the PWM pins to PWM and installs an SSDT with one `RKCP3007` device per pin |
| [rk3xuart](../drivers/serial/rk3xuart) | this repository | SerCx2 driver for the UARTs |
| [rkpwm](../drivers/pwm/rkpwm) | this repository | driver for the PWM pins |
| rk3xgpio, rk3xi2c, [rk3xspi](../drivers/spi/rk3xspi) | this repository | the controllers RhProxy hands to applications. Already installed with the other drivers |
| `rhproxy.sys` | Windows | inbox. Microsoft documents it for Windows IoT and Windows Enterprise (build 15063 on); check that it is there (below) |

The options are under Setup, ACPI / Device Tree (TaishanPi 1M: 40-pin
header), and take effect at the next boot. They need ACPI mode (the default). They do nothing for Linux with
a device tree.

UART and GPIO/I2C/SPI need edk2-rk3576 0.5.0 or later. PWM, and everything
on the TaishanPi 1M, need a firmware build that has the options; no release
has them yet.

The debug console (UART0, on the TaishanPi 1M UART2) is never one of the
header UARTs, and rk3xuart refuses to start on it.

## Why a UART driver of our own

The inbox `serial.sys` only handles 16550 registers one byte apart, and does
not clear the DesignWare busy-detect interrupt; the RK3576 UARTs have 32-bit
registers four bytes apart. rk3xuart is a SerCx2 driver (PIO, no DMA). It
publishes a `GUID_DEVINTERFACE_COMPORT` interface (from the firmware's
`"SerCx-FriendlyName"`), which `Windows.Devices.SerialCommunication` finds,
and also creates `COMn` for UARTn in `HKLM\HARDWARE\DEVICEMAP\SERIALCOMM`.
Details: the driver's [README](../drivers/serial/rk3xuart/README.md).

## Pin maps

Header pin numbers are the board's. "Windows pin" is the number an
application passes to `GpioController.OpenPin`: pins are numbered in the
order the firmware lists them, from 0 (sequential numbering; the header's
pins sit on four GPIO controllers, so the SoC numbers cannot be used). The
UART pins come last and exist as GPIOs only while "40-pin UART" is off, so
switching the UARTs does not renumber the other pins. With "40-pin PWM" on,
the PWM pins leave the list and the pins after them move up. Pins not listed are
power, ground, not connected, or used on the board.

All header signals are 3.3 V. The firmware does not change a GPIO pin's
direction, level or pull; a pin keeps the pull it comes out of reset with (a
pull-down on most RK3576 pins), whichever drive mode an application selects,
because rk3xgpio does not program pulls. `GPIO-SupportedDriveModes` is
therefore input and push-pull output only.

### TaishanPi 3M

From LCKFB's 40-pin table (`泰山派3M-RK3576开发板40Pin_v1.3`), checked against
mainline `rk3576-pinctrl.dtsi`.

| Use | Header pins | SoC | Name in Windows |
|---|---|---|---|
| UART4 (M0) | TX 8, RX 10 | GPIO2_D0, GPIO2_D1 | port `UART4` and a COM name |
| UART8 (M1) | TX 37, RX 40 | GPIO2_A6, GPIO2_A7 | port `UART8` and a COM name |
| I2C7 (M1) | SDA 3, SCL 5 | GPIO3_A1, GPIO3_A0 | `I2C7` (the default I2C bus) |
| I2C8 (M2) | SDA 27, SCL 28 | GPIO2_B7, GPIO2_B6 | `I2C8` |
| SPI1 (M1) | MOSI 19, MISO 21, SCLK 23, CS0 24, CS1 26 | GPIO2_C2, C3, C5, C4, C1 | `SPI1`, chip selects 0 and 1 |

| Windows pin | Header pin | SoC | | Windows pin | Header pin | SoC |
|---|---|---|---|---|---|---|
| 0 | 7 | GPIO4_A6 | | 10 | 32 | GPIO2_C7 |
| 1 | 11 | GPIO4_A4 | | 11 | 33 | GPIO4_A7 |
| 2 | 12 | GPIO0_B5 | | 12 | 35 | GPIO0_D2 |
| 3 | 13 | GPIO2_C6 | | 13 | 36 | GPIO2_D7 |
| 4 | 15 | GPIO0_C7 | | 14 | 38 | GPIO3_A2 |
| 5 | 16 | GPIO0_C6 | | 15 | 8 (UART off) | GPIO2_D0 |
| 6 | 18 | GPIO3_A3 | | 16 | 10 (UART off) | GPIO2_D1 |
| 7 | 22 | GPIO2_D6 | | 17 | 37 (UART off) | GPIO2_A6 |
| 8 | 29 | GPIO2_C0 | | 18 | 40 (UART off) | GPIO2_A7 |
| 9 | 31 | GPIO2_B0 | | | | |

The console is on the board's separate debug connector, not on the header.

### CM5-IO

From ArmSoM's CM5-IO V1.1 schematic (sheet 7, 40-pin connector J4) and
mainline `rk3576-pinctrl.dtsi`. Header pins 8 and 10 carry UART0, the debug
console, and are left alone. UART4 (pins 16/18 in its M0 option) is not
offered: the CM5 module's Bluetooth uses UART4. Pin 28 is the fan's PWM when
the board's fan option resistor is fitted, and is left out. Pin 22 is an ADC
input, not a GPIO.

| Use | Header pins | SoC | Name in Windows |
|---|---|---|---|
| UART2 (M1) | RX 3, TX 5 | GPIO4_B4, GPIO4_B5 | port `UART2` and a COM name |
| I2C4 (M3) | SDA 27, SCL 29 | GPIO3_B7, GPIO3_C0 | `I2C4` |
| SPI3 (M0) | MOSI 19, MISO 21, SCLK 23, CS0 24 | GPIO3_A1, A2, A0, A3 | `SPI3`, chip select 0 |

| Windows pin | Header pin | SoC | Note |
|---|---|---|---|
| 0 | 7 | GPIO0_C4 | also the IR receiver's line |
| 1 | 16 | GPIO2_D1 | the red LED |
| 2 | 18 | GPIO2_D0 | the green LED (the firmware's status LED) |
| 3 | 3 (UART off) | GPIO4_B4 | |
| 4 | 5 (UART off) | GPIO4_B5 | |

### ROCK 4D

From Radxa's ROCK 4D 40-pin table (radxa-docs, `rock4d/hardware-use/40-pin-gpio`)
and mainline `rk3576-pinctrl.dtsi`. Pins 8 and 10 are UART0, the debug
console. Pins 27/28 are I2C6 with the board's EEPROM at 0x50 (mainline
`&i2c6`), so they are offered as an I2C bus, not as GPIOs.

| Use | Header pins | SoC | Name in Windows |
|---|---|---|---|
| UART4 (M1) | TX 11, RX 15 | GPIO1_C4, GPIO1_C5 | port `UART4` and a COM name |
| UART7 (M0) | TX 16, RX 18 | GPIO2_B6, GPIO2_B7 | port `UART7` and a COM name |
| I2C8 (M1) | SDA 3, SCL 5 | GPIO1_C7, GPIO1_C6 | `I2C8` (the default I2C bus) |
| I2C6 (M3) | SDA 27, SCL 28 | GPIO4_C7, GPIO4_C6 | `I2C6` (EEPROM at 0x50) |
| SPI1 (M0) | MOSI 19, MISO 21, SCLK 23, CS0 24, CS1 26 | GPIO1_B5, B6, B4, B7, GPIO1_C0 | `SPI1`, chip selects 0 and 1 |

| Windows pin | Header pin | SoC | | Windows pin | Header pin | SoC |
|---|---|---|---|---|---|---|
| 0 | 7 | GPIO1_C3 | | 9 | 36 | GPIO1_D4 |
| 1 | 12 | GPIO1_D1 | | 10 | 37 | GPIO3_A3 |
| 2 | 13 | GPIO2_C0 | | 11 | 38 | GPIO1_D3 |
| 3 | 22 | GPIO2_D7 | | 12 | 40 | GPIO1_D0 |
| 4 | 29 | GPIO3_A2 | | 13 | 11 (UART off) | GPIO1_C4 |
| 5 | 31 | GPIO1_C1 | | 14 | 15 (UART off) | GPIO1_C5 |
| 6 | 32 | GPIO1_D5 | | 15 | 16 (UART off) | GPIO2_B6 |
| 7 | 33 | GPIO1_C2 | | 16 | 18 (UART off) | GPIO2_B7 |
| 8 | 35 | GPIO1_D2 | | | | |

### TaishanPi 1M

From LCKFB's IO table and mainline `rk3568-pinctrl.dtsi`. The debug console
(UART2) is on its own connector.

| Use | Header pins | SoC | Name in Windows |
|---|---|---|---|
| UART3 (M1) | TX 8, RX 10 | GPIO3_B7, GPIO3_C0 | port `UART3` and a COM name |
| I2C2 (M0) | SDA 3, SCL 5 | GPIO0_B6, GPIO0_B5 | `I2C2` (the default I2C bus) |
| I2C3 (M1) | SDA 27, SCL 28 | GPIO3_B6, GPIO3_B5 | `I2C3` |
| SPI3 (M1) | MOSI 19, MISO 21, SCLK 23, CS0 24 | GPIO4_C3, C5, C2, C6 | `SPI3`, chip select 0 |

| Windows pin | Header pin | SoC | | Windows pin | Header pin | SoC |
|---|---|---|---|---|---|---|
| 0 | 7 | GPIO1_A4 | | 10 | 36 | GPIO3_C3 |
| 1 | 11 | GPIO3_A1 | | 11 | 37 | GPIO0_B7 |
| 2 | 13 | GPIO3_A2 | | 12 | 38 | GPIO3_B3 |
| 3 | 15 | GPIO3_A3 | | 13 | 40 | GPIO3_B4 |
| 4 | 16 | GPIO3_A4 | | 14 | 12 (PWM off) | GPIO3_C4 |
| 5 | 18 | GPIO3_A5 | | 15 | 32 (PWM off) | GPIO3_C5 |
| 6 | 22 | GPIO3_A6 | | 16 | 33 (PWM off) | GPIO3_B1 |
| 7 | 26 | GPIO3_A7 | | 17 | 35 (PWM off) | GPIO3_B2 |
| 8 | 29 | GPIO3_B0 | | 18 | 8 (UART off) | GPIO3_B7 |
| 9 | 31 | GPIO3_C2 | | 19 | 10 (UART off) | GPIO3_C0 |

### PWM pins

With "40-pin PWM" on. The fan and backlight outputs are not among them.

| Board | Header pin: name in Windows |
|---|---|
| TaishanPi 3M | 12: `PWM1_CH1`, 29: `PWM1_CH0`, 35: `PWM1_CH5` |
| CM5-IO | 16: `PWM2_CH1` (red LED), 18: `PWM2_CH0` (green LED) |
| ROCK 4D | 13: `PWM1_CH0`, 33: `PWM1_CH2`, 35: `PWM1_CH3`, 38: `PWM1_CH4` |
| TaishanPi 1M | 12: `PWM14`, 32: `PWM15`, 33: `PWM8`, 35: `PWM9` |

## Install

1. In the firmware's Setup, turn on the options you need. Save and restart.
2. The [driver package](drivers.md) has rk3xuart and rkpwm. To add one alone:
   `pnputil /add-driver rk3xuart.inf /install`.
3. Check rhproxy is on the system:
   `reg query HKLM\SYSTEM\CurrentControlSet\Services\rhproxy` and
   `dir C:\Windows\INF\rhproxy.inf`. Device Manager should then show
   "Resource Hub proxy device" under System devices, started. Problem code
   51 means one of the controllers it names (GPIO, I2C or SPI) has not
   started.

## Use

UART, with TX wired to RX:

```
serialtest list
serialtest UART4 --sweep
serialtest COM5 --baud 115200 --bytes 65536
```

Windows picks each UART's COM number (one no other device holds, so not
necessarily COM4 for UART4); `serialtest list` shows it.

[serialtest](../tools/serialtest) is in the CI artifact `rk3576-woa-serialtest-arm64`.
Any terminal program that takes a COM name works too.

GPIO, I2C and SPI, from Windows PowerShell 5.1 (`powershell.exe`, not
PowerShell 7, which cannot load WinRT types), with the scripts in
[tools/pin40](../tools/pin40):

```
powershell -ExecutionPolicy Bypass -File gpio-blink.ps1 -List
powershell -ExecutionPolicy Bypass -File gpio-blink.ps1 -Pin 1 -Count 10
powershell -ExecutionPolicy Bypass -File i2c-scan.ps1 -Bus I2C7
```

PWM: list the pins, then 1 kHz at 25 % for 10 seconds. The output goes off
when the script ends.

```
powershell -ExecutionPolicy Bypass -File pwm.ps1
powershell -ExecutionPolicy Bypass -File pwm.ps1 -Name PWM1_CH1 -Hz 1000 -Duty 25 -Seconds 10
```

Microsoft's GpioTestTool, I2cTestTool, SpiTestTool and MinComm
(Windows-iotcore-samples, `BusTools`) work against the same names.

## Limits

- Baud rates come from a 24 MHz UART clock divided by 16 and a whole
  number, and anything more than 3 % off is refused: 1200 to 115200 and
  500000, 750000, 1500000 work; 230400, 460800 and 921600 do not (7 %, 8.5 %
  and 18 % off). The clock is the firmware's (`clock-frequency` in `_DSD`);
  a later firmware can raise it without a driver change.
- No flow control and no modem lines: the header has TX and RX only.
  Hardware or XON/XOFF flow control is refused; DTR and RTS can be set and
  read back but drive nothing; CTS and DSR read as asserted.
- No DMA: the UARTs are interrupt driven, 64-byte FIFOs, a 4 KiB receive
  buffer in the driver. Fine for the usual header speeds.
- SPI: 8-bit frames only, modes 0 to 3, 3.1 kHz to 50 MHz (rk3xspi).
- PWM: up to 2.4 MHz, duty in steps of 41.7 ns, one program at a time per
  pin.
- No runtime pin muxing: a pin's function is fixed at boot by the setup
  options. With "40-pin GPIO/I2C/SPI for apps" on, the I2C and SPI pins are
  buses, not GPIOs.

## Test it

Everything needs one jumper wire; use a scope or an LED with a resistor for
PWM.

1. UART: wire TX to RX, `serialtest UART3 --sweep` (the port's name on your
   board).
2. GPIO: `gpio-blink.ps1 -List`, then `gpio-blink.ps1 -Pin 0` with an LED or
   a meter on that pin.
3. I2C: `i2c-scan.ps1 -Bus I2C2` with a 3.3 V I2C device wired.
4. SPI: wire MOSI to MISO, SpiTestTool loopback.
5. PWM: `pwm.ps1 -Name <name> -Hz 1000 -Duty 25`; the pin is low again when
   the script ends.
