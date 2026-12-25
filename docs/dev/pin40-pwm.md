# 40-pin header PWM (design note, TaishanPi 3M)

Status: driver skeleton in `rk3xpwm` (drivers/pwm), firmware on edk2-rk3576 branch header-pins (PWM2 ch6 pin 22, ch7 pin 36); neither compiled with the WDK nor run on a board. GPIO, I2C, SPI and UART are covered by
[pin40.md](pin40.md); PWM is missing. This note collects what an
implementation needs. Items marked "to check" are not proven by a file on
disk.

## 1. Header pins that have a PWM function

Header pin to SoC pin: [pin40.md](pin40.md), TaishanPi 3M section.
PWM function and mux value: `linux-next-v8/arch/arm64/boot/dts/rockchip/rk3576-pinctrl.dtsi`
(groups `pwmNmM_chC`, third cell is the mux value).

| Header pin | SoC pin | PWM function (group) | Mux | Today's use in pin40.md |
|---|---|---|---|---|
| 12 | GPIO0_B5 | PWM1 ch1, M0 (`pwm1m0_ch1`) | 12 | GPIO, Windows pin 2 |
| 35 | GPIO0_D2 | PWM1 ch5, M0 (`pwm1m0_ch5`) | 12 | GPIO, Windows pin 12 |
| 29 | GPIO2_C0 | PWM1 ch0, M2 (`pwm1m2_ch0`) | 13 | GPIO, Windows pin 8 |
| 13 | GPIO2_C6 | PWM1 ch5, M2 (`pwm1m2_ch5`) | 13 | GPIO, Windows pin 3 |
| 32 | GPIO2_C7 | PWM0 ch1, M2 (`pwm0m2_ch1`) | 13 | GPIO, Windows pin 10 |
| 22 | GPIO2_D6 | PWM2 ch6, M2 (`pwm2m2_ch6`) | 13 | GPIO, Windows pin 7 |
| 36 | GPIO2_D7 | PWM2 ch7, M2 (`pwm2m2_ch7`) | 13 | GPIO, Windows pin 13 |
| 33 | GPIO4_A7 | PWM2 ch6, M0 (`pwm2m0_ch6`) | 13 | GPIO, Windows pin 11 |
| 8 | GPIO2_D0 | PWM2 ch0, M2 (`pwm2m2_ch0`) | 13 | UART4 TX |
| 10 | GPIO2_D1 | PWM2 ch1, M2 (`pwm2m2_ch1`) | 13 | UART4 RX |
| 26 | GPIO2_C1 | PWM1 ch1, M2 (`pwm1m2_ch1`) | 13 | SPI1 CS1 |
| 19 | GPIO2_C2 | PWM1 ch2, M2 (`pwm1m2_ch2`) | 13 | SPI1 MOSI |
| 21 | GPIO2_C3 | PWM0 ch0, M2 (`pwm0m2_ch0`) | 13 | SPI1 MISO |
| 24 | GPIO2_C4 | PWM1 ch3, M2 (`pwm1m2_ch3`) | 13 | SPI1 CS0 |
| 23 | GPIO2_C5 | PWM1 ch4, M2 (`pwm1m2_ch4`) | 13 | SPI1 SCLK |

No PWM group in that file for the other header pins: GPIO4_A4, GPIO4_A6,
GPIO0_C6, GPIO0_C7, GPIO3_A0 to A3, GPIO2_A6, GPIO2_A7, GPIO2_B0, GPIO2_B6,
GPIO2_B7.

Board use, to keep apart:

- Backlight is PWM2 ch2 (0x2ADE2000) and the fan is PWM2 ch3 (0x2ADE3000, pin
  `pwm2m3_ch3`, GPIO3_D0): `Platform/LCKFB/TaishanPi3M/AcpiTables/Dsdt.asl`
  line 277 and `AcpiTables/Fan.asl` line 71 in edk2-rk3576 `origin/main`.
  Neither pin is on the header, so no header pin is excluded for that reason.
- The same channel number on two pins is one output. Pins 22 and 33 are both
  PWM2 ch6; pins 12 and 26 are both PWM1 ch1; pins 35 and 13 are both PWM1
  ch5. Offer one pin per channel.
- First candidates are the eight pins that are plain GPIOs today (top of the
  table). The UART4 and SPI1 pins should stay with their buses.
- The mainline 3M device tree (`rk3576-lckfb-tspi-3m.dts` in linux-next-v8)
  contains no `pwm` at all, so it neither confirms nor contradicts this.

## 2. The RK3576 PWM controller

- Mainline (linux-next-v8) has no driver: `linux/drivers/pwm/` holds only
  `pwm-rockchip.c`, nothing in `drivers/` or `Documentation/` matches
  `rk3576-pwm`, and `rk3576.dtsi` has no `pwm@` node.
- Sources that do have it, as cited in
  `Silicon/Rockchip/RK3576/Library/Rk3576PwmLib/Rk3576PwmLib.c` (edk2-rk3576
  `origin/main`): the vendor kernel's `linux/drivers/pwm/pwm-rockchip.c`
  (`pwm_data_v4_rk3576`), and the PWMv4 patch Armbian carries
  (`patch/kernel/archive/rockchip64-7.3/rk3576-pwm-v5-with-fix-for-v7.2.patch`).
  Rk3576PwmLib itself is working code for PWM2 and runs the 3M's fan and
  backlight; start from it.
- PWM2: eight channels, each its own 4 KiB block at 0x2ADE0000 + n * 0x1000.
- Registers per channel (Rk3576PwmLib.c):

  | Offset | Name | Content |
  |---|---|---|
  | 0x000 | VERSION | major in [31:24], 0x04 for PWMv4 |
  | 0x004 | ENABLE | bit 0 PWM_CLK_EN, bit 1 PWM_EN, bit 2 CTRL_UPDATE_EN (write 1 to commit CTRL/PERIOD/DUTY/OFFSET) |
  | 0x008 | CLK_CTRL | [15] global clock select, [14:13] source (0 = CRU clock), prescale and scale below |
  | 0x00C | CTRL | mode (1 = continuous), bit 2 duty polarity, bit 3 inactive polarity, bit 5 unaligned |
  | 0x010 | PERIOD | in PWM clock cycles, plain 32 bit |
  | 0x014 | DUTY | in PWM clock cycles, plain 32 bit |
  | 0x018 | OFFSET | plain 32 bit |

  ENABLE, CLK_CTRL and CTRL take a write mask in the upper 16 bits (the ENABLE
  mask is [18:16], see Fan.asl). PERIOD, DUTY and OFFSET do not. Program
  PERIOD and DUTY before enabling; the library notes that the other order
  failed on the 3M.
- PWM2 clocks (CRU at 0x27200000): PCLK_PWM2 gate CLKGATE_CON(20) bit 4;
  CLK_PWM2 mux CLKSEL_CON(74) bits [7:6] (cpll/10, cpll/20, xin24m), gate
  CLKGATE_CON(20) bit 5. The firmware selects xin24m, so the counter runs at
  24 MHz.
- To check: base addresses, channel block layout, clocks and resets of PWM0
  (2 channels) and PWM1 (6 channels). Nothing on disk in mainline gives them;
  take them from the vendor `rk3576.dtsi` and `clk-rk3576.c`. Resets for PWM2
  are also not recorded in Rk3576PwmLib.

## 3. The Windows side

Checked against `~/Desktop/wdk-headers-26100/wdk-headers-10.0.26100.0` only.

- There is no `pwmcx.h` and no PWM class extension header. Present:
  `shared/pwm.h` and `km/pwmutil.h` (the latter not read for this note).
- So the KMDF driver implements the interface in `shared/pwm.h` itself.
- Device interface: `GUID_DEVINTERFACE_PWM_CONTROLLER`,
  `{60824B4C-EED1-4C9C-B49C-1B961461A819}`.
- IOCTLs in the header:
  - `IOCTL_PWM_CONTROLLER_GET_INFO` (`PWM_CONTROLLER_INFO`)
  - `IOCTL_PWM_CONTROLLER_GET_ACTUAL_PERIOD`
  - `IOCTL_PWM_CONTROLLER_SET_DESIRED_PERIOD`
  - `IOCTL_PWM_PIN_GET_ACTIVE_DUTY_CYCLE_PERCENTAGE`
  - `IOCTL_PWM_PIN_SET_ACTIVE_DUTY_CYCLE_PERCENTAGE`
  - `IOCTL_PWM_PIN_GET_POLARITY`
  - `IOCTL_PWM_PIN_SET_POLARITY`
  - `IOCTL_PWM_PIN_START`
  - `IOCTL_PWM_PIN_STOP`
  - `IOCTL_PWM_PIN_IS_STARTED`
- To check against Microsoft's PWM DDI documentation: how a pin is opened
  (file name under the controller interface), sharing rules, the units of
  period and duty, and that `Windows.Devices.Pwm` finds a controller through
  this interface without rhproxy.
- The header's model is one period per controller and a duty cycle per pin.
  An RK3576 channel has its own PERIOD register, so one Windows controller
  per channel with a single pin is the direct mapping.

## 4. Plan

1. Firmware: a new setup option "40-pin PWM (experimental)", off by default,
   next to the two existing ones; not folded into the GPIO/I2C/SPI option.
2. When on: set the pin mux from the table, enable the channel's clocks at
   24 MHz, install an SSDT with one device per offered channel.
3. ACPI device: a new `_HID` (next free `RKCP` number, to pick), `_CRS` with
   the channel's 4 KiB MMIO block, `_DSD` with the clock frequency and a
   friendly name such as `PWM2_CH7`.
4. A pin offered as PWM leaves the rhproxy GPIO list, as the UART pins do.
   Put the PWM capable pins last in the GPIO list so the others keep their
   Windows pin numbers.
5. Start with PWM2 channels only (pins 22 or 33, and 36): Rk3576PwmLib
   already covers PWM2. Add PWM0 and PWM1 once their bases are confirmed.
6. Driver: `rk3xpwm` (drivers/pwm), KMDF, one device per channel, implementing
   the `shared/pwm.h` IOCTLs and `GUID_DEVINTERFACE_PWM_CONTROLLER`.
7. The driver never touches PWM2 ch2 and ch3 (backlight, fan); the firmware
   simply does not describe them.
8. User access: `Windows.Devices.Pwm` if the check in section 3 holds, plus a
   small command line tool `pwmtest` (list, set period, set duty, start,
   stop) that uses the IOCTLs directly.
9. Board test: scope or LED on pin 36, 1 kHz at 25, 50, 75 percent; fan and
   backlight unchanged; option off leaves the GPIO list as it is today.
