# rk3xpwm
KMDF driver for one Rockchip PWMv4 channel (RK3576), `ACPI\RKCP3007`.
State: skeleton. Not compiled with the WDK, not run on a board.

- One ACPI device per channel: `_UID` = channel, one 4 KiB memory block,
  `_DSD` `clock-frequency` (Hz) and `rockchip,pwm-name`. The firmware muxes
  the pin and enables the clocks.
- Each device is one Windows PWM controller with one pin (pin 0). It
  registers `GUID_DEVINTERFACE_PWM_CONTROLLER` and handles the ten
  `IOCTL_PWM_*` of the WDK's `shared/pwm.h`.
- Open the interface path for the controller, `<path>\0` for the pin. The pin
  opens once; pin IOCTLs need the pin handle.
- Period: picoseconds, rounded to whole clock cycles, 2 to 2^32 - 1 cycles
  (83 ns to 179 s at 24 MHz). Outside that range: `STATUS_INVALID_PARAMETER`.
- Duty: 64 bit fraction, rounded to cycles of the current period.
- The output stops on pin close and on D0Exit.

Host test: `cd test && gcc -Wall -I.. test_pwm_logic.c ../pwm_logic.c && ./a.out`

To check:
- WDK build (`build.cmd`); nothing here has seen the compiler.
- Pin file name and sharing rules against Microsoft's PWM DDI documentation.
- That `Windows.Devices.Pwm` lists the controller; no interface property is set.
- Polarity bits of CTRL (duty / inactive polarity) on a scope.
- The `_DSD` UUID is not compared; INF security lets Users open the device.
