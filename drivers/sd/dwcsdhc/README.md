# Synopsys DesignWare SD/eMMC Host Controller Driver
This is a driver for the DesignWare Core SD/eMMC Host Controller found in RK35xx SoCs.

It is a miniport that works in conjunction with sdport.sys, which implements the actual SD/SDIO/eMMC protocols and WDM interfaces.

## Hardware details
The controller itself is SDHCI-compliant, with some peculiarities and a few more on Rockchip's implementation:
- HS400 has a custom setting.
- the clock divider is not functional, requiring clock rate changes via CRU instead.
- the PHY Delay Lines (DLL) need to be configured depending on bus speed mode, especially for HS200/HS400(ES).

## Supported features
- ADMA2 transfers
- up to HS SDR52 speed mode (52 MB/s)
- HS200 (200 MB/s bus) on the RK3588, experimental, off unless the firmware's setup option "eMMC HS200 in Windows (experimental)" sets the ACPI integer `EHS2` to 1. Board-tested on the TaishanPi 4M: 136 MB/s read, 121 MB/s write. If the delay lines, the tuning or any later transfer fails, the driver goes back to 52 MHz until the next boot and says so in the System event log. To turn it off, turn the setup option off.
- the same HS200 on the RK3576 (TaishanPi 3M, CM5-IO), not yet tried on a board. Its firmware has no setup option for it, so the switch is in the registry, for either chip: as administrator `reg add HKLM\SYSTEM\CurrentControlSet\Services\dwcsdhc\Parameters /v Hs200 /t REG_DWORD /d 1 /f`, then restart. Back the eMMC up first. If Windows no longer starts, open the command prompt of Windows RE, whose own driver ignores the value: `reg load HKLM\S C:\Windows\System32\config\SYSTEM`, `reg delete HKLM\S\ControlSet001\Services\dwcsdhc\Parameters /v Hs200 /f`, `reg unload HKLM\S`.
- the same HS200 on the RK3566 (TaishanPi 1M), not yet tried on a board, with the one extra bit mainline sets for this older controller revision. The switch is the same registry value; back the eMMC up first.
- crash dump (`dump_dwcsdhc.sys` under dumpsdport), off unless `Parameters\CrashDump` is 1, not yet tried on a board; see [docs/dev/crashdump.md](../../../docs/dev/crashdump.md)

## To-do
* HS400 Enhanced Strobe: sdport never asks a miniport for it

## Credits
The driver is based on Microsoft's [sdhc sample](https://github.com/microsoft/Windows-driver-samples/tree/main/sd/miniport/sdhc) with a few fixes from [bcm2836sdhc](https://github.com/raspberrypi/windows-drivers/tree/master/drivers/sd/bcm2836/bcm2836sdhc) in regard to request completion and interrupts handling.
