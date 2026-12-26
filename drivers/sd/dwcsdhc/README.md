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
- HS400 with enhanced strobe (200 MHz, both edges), where the eMMC has it. sdport does not know this mode: the driver goes on to it by itself after HS200 has been tuned, and answers sdport's CMD16, which is illegal there, with a status request. After more than five bus errors, or when the card has to be identified again, it is given up until the next start.
- on the TaishanPi 3M this is on by default, from the second start of a new Windows on; on the other RK3576 boards `Hs200` = 1 turns it on. An eMMC without HS400 stays at 52 MHz. To turn it off, as administrator `reg add HKLM\SYSTEM\CurrentControlSet\Services\dwcsdhc\Parameters /v NoFastEmmc /t REG_DWORD /d 1 /f`, then restart. `Hs200` = 1 asks for HS200 on any board, `NoHs400` = 1 stops there.
- crash dump (`dump_dwcsdhc.sys` under dumpsdport), off unless `Parameters\CrashDump` is 1; board-tested on the TaishanPi 3M, at 52 MHz; see [docs/dev/crashdump.md](../../../docs/dev/crashdump.md)

## Credits
The driver is based on Microsoft's [sdhc sample](https://github.com/microsoft/Windows-driver-samples/tree/main/sd/miniport/sdhc) with a few fixes from [bcm2836sdhc](https://github.com/raspberrypi/windows-drivers/tree/master/drivers/sd/bcm2836/bcm2836sdhc) in regard to request completion and interrupts handling.
