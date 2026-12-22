# rkpwm: PWM pins of the 40-pin header

English | [简体中文](README.zh-CN.md)

A KMDF driver that gives programs the PWM pins of the 40-pin header. It
publishes Windows' PWM controller interface, so `Windows.Devices.Pwm` and the
`pwm.h` IOCTLs work. Which pins, per board, and how to use them:
[docs/pin40.md](../../../docs/pin40.md).

It binds `ACPI\RKCP3007`, one device per channel, which the firmware declares
only while its "40-pin PWM" option is on. The firmware sets the pin and the
clock; the driver writes the channel's own registers and nothing else.

- **Channels.** Only the ones in [pwm_logic.h](pwm_logic.h) start. The fan and
  backlight channels are not in it and are refused.
- **Range.** From a 24 MHz clock: 2.4 MHz down to one period in 179 seconds.
  Duty steps are one clock (41.7 ns).
- **Off by default.** The output goes off when the program closes the pin, or
  ends, and when Windows shuts down.
- **Sharing.** One program at a time can drive a pin, any number can read it.
  Users can open it without administrator rights.

`test/pwm_logic_test.c` checks the channel table, the period and duty
arithmetic and the register sequences on any computer. CI runs it.
