# Sleep, hibernation and restart

What Windows offers comes from two places in the firmware's tables:

- `LOW_POWER_S0_IDLE_CAPABLE` in the FADT flags: Modern Standby.
- `HW_REDUCED_ACPI`: with it Windows always counts S4 and S5 as supported;
  `\_S4` is not looked up. `\_S1` to `\_S3` must not exist: `acpi.sys`
  stops with bugcheck 0xA5 (0x11, 0xD) when it finds one.

(From `ntoskrnl.exe` 22621.4317 and `acpi.sys` 22621.3810.)

| | RK3566 | RK3576 | RK3588 |
|---|---|---|---|
| S1 to S3 | no | no | no |
| Modern Standby | offered by the firmware, not tested, not planned | no | no |
| Hibernation, Fast Startup | off (install script) | off (install script) | off (install script) |
| Display off | yes | yes | yes |

An HDMI monitor stays lit with a black picture when the display is off: the
GPU driver does not stop the HDMI signal. The DSI screen's backlight goes off.

## Hibernation

Needs three things:

1. A FACS, or `PowerSimulateHiberBugcheck` bit 0x40. Without both Windows
   takes the FACS address from the FADT, which is 0, reads physical address 0
   and stops with a WHEA bugcheck. This is
   [whea_shutdown_fix](../../drivers/whea_shutdown_fix/README.md). The
   firmware setting "Hibernation (experimental)" adds the FACS.
2. A disk driver that writes in the dump path. eMMC: `dwcsdhc` with
   `Parameters\CrashDump` 1 ([crashdump.md](crashdump.md)). SD card: no,
   `dwcmshc` cannot set the card clock there.
3. Drivers that set their hardware up again: after hibernation the board has
   been off, and `EvtDevicePrepareHardware` does not run again.

`tools/woa-debug/power-states.ps1` shows the state and has the switches.
Status: not tested on a board.
