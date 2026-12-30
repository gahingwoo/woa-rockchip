# Installing Windows: details

English | [简体中文](INSTALL.zh-CN.md)

The steps for users are in [Install Windows](../INSTALL.md). This page has the
reasons, what the script does, the disk layout and notes per board.

Install Windows 11 23H2 on the eMMC of an ArmSoM CM5-IO or a JLCLab (LCKFB)
TaishanPi 3M with the WinPE stick from this repository. Board-tested on both
boards. The Radxa ROCK 4D has no eMMC and runs Windows from NVMe; see
[its notes](#radxa-rock-4d). New boards start at
[edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576#from-a-new-board-to-windows-or-linux).
[Maskrom Studio](https://github.com/gahingwoo/maskrom-studio) does the same
install from a PC over USB.

## Which Windows

This table is for the RK3576 boards. RK3576 is ARMv8.0. Windows 11 24H2 and later need ARMv8.1 atomics and cannot
run on it.

| Target | Build | |
|---|---|---|
| Windows 10 ARM64 22H2 | 19045 | runs; tested on the CM5-IO and the TaishanPi 3M |
| Windows 11 23H2 | 22631 | works; the one tested most |
| Windows 11 24H2 and later | 26100+ | cannot boot |

`dism /Get-ImageInfo` shows an image's build. On the RK3576 the
deploy script refuses anything newer than 25999.

## Why not Windows Setup

Setup does not see the eMMC (no driver for its controller), refuses boards
without TPM 2.0 and Secure Boot, and refuses the CM5-IO's eMMC as smaller
than 64 GB. The installed system also needs test signing from its first
boot. So the image is applied with DISM from this repository's WinPE.

## What you need

- The firmware from
  [edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576/releases/latest),
  written to the eMMC **as the whole image** (it creates the firmware
  partition the script checks for). From the browser:
  [flash.gahingwoo.com](https://flash.gahingwoo.com/), "UEFI firmware, whole
  image". How: [edk2-rk3576 flashing](https://edk2-rk3576.gahingwoo.com/flash.html).
- The WinPE image from this repository's
  [latest release](https://github.com/gahingwoo/woa-rockchip/releases/latest)
  (`woa-rockchip-winpe-<version>.img.xz`), and a USB stick large enough for it and `install.wim`.
- `install.wim` or `install.esd` from a Windows 11 23H2 ARM64 ISO.
- A USB keyboard. On the TaishanPi 3M, an HDMI monitor or LCKFB's DSI screen.

Do not use older parts: firmware before 0.3.0 (TaishanPi 3M) or 0.4.0
(CM5-IO) and the 0.1.0 drivers ran the eMMC at 148.5 MHz and could corrupt
files silently.

Use edk2-rk3576 [0.6.2](https://github.com/gahingwoo/edk2-rk3576/releases/tag/0.6.2); 0.5.0 is the oldest that works. Older releases cannot start Windows on the
ROCK 4D, and lack touch, Bluetooth, audio and USB-C on the TaishanPi 3M.

The finished layout: firmware in eMMC partition 1 (untouched), Windows on the
rest of the eMMC, any NVMe untouched.

## Steps

1. Write the WinPE image to the USB stick. It has one 515 MB FAT32
   partition, `WINPE`, with `woa-deploy\`, `woa-debug\` and the signed drivers
   in `woa-drivers\`; the rest of the stick is unallocated.
2. In the unallocated space, create an exFAT or NTFS partition and copy
   `sources\install.wim` (or `.esd`) onto it. FAT32 cannot hold it.
3. Take any SD card out of the board. The script stops if it sees more than
   one SD/eMMC disk.
4. Plug the stick into a USB-A port. (On the TaishanPi 3M, the USB-C port
   works only for a device attached before power-on.)
5. Power on, open the firmware's boot menu and boot the stick.
6. Wait for the collector to finish. It prints the stick's drive letter.
7. Run, with that drive letter:

   ```
   E:\woa-deploy\deploy-windows.cmd
   ```

8. Type `ERASE` when it asks.
9. When it has finished, remove the stick and reboot.

Windows finishes its setup (OOBE can finish offline) and reaches the
desktop, which shows "Test Mode".

The script's log is `woa-deploy\deploy.log` on the stick.

## What the script does

1. Finds the eMMC (the one `SD\` disk, at least 28 GB, 14 GB on the TaishanPi 1M) and
   checks that its first partition is the firmware (offset 32768, length
   67076096). Anything else and it stops without writing.
2. Finds the image, lists its editions, and refuses non-ARM64 images and
   builds newer than 25999.
3. Asks you to type `ERASE`, deletes every partition after the first, and
   creates an ESP, an MSR and an NTFS partition.
4. Applies the image with `/Compact` (not on the TaishanPi 4M), adds the
   drivers, runs `bcdboot`, turns on test signing, makes `dwcsdhc` and
   `sdstor` boot-start, disables `sdbus`, turns off hibernation and Fast
   Startup, and sets `BypassNRO` so OOBE finishes offline.

## First boot

The firmware tries the SD slot and USB before the eMMC, then boots
`\EFI\Boot\bootaa64.efi` from the eMMC's ESP; `bcdboot`'s boot entry does not
reach the firmware unless "Save OS Variable Changes to eMMC" is on.

After the first boot:

- set the clock up as in [troubleshooting](troubleshooting.md#the-clock-is-wrong-after-every-boot)
  (TaishanPi 3M);
- install the [driver package](https://github.com/gahingwoo/woa-rockchip/releases/latest) `rockchip-drivers-arm64-<version>.zip`:
  `install.cmd /online <board>`, then restart. It has every driver,
  the GPU's included ([driver package](../../tools/rk3576-drivers/README.md)).

`tools/woa-deploy/add-drivers.cmd` adds or updates drivers in an existing
installation from WinPE without erasing it. Other ways:
[drivers](drivers.md).

## Board notes

### ArmSoM CM5-IO

- The CM5 module has 32, 64 or 128 GB of eMMC; Windows gets all of it
  after the firmware partition. Only the 32 GB one (29 GB in Windows) is
  board-tested; 64 and 128 GB are CI only.
- Windows sees the NVMe; the script leaves it alone.

### JLCLab (LCKFB) TaishanPi 3M

- The eMMC is 32, 64 or 128 GB. The 64 GB one (62008590336 bytes) is
  board-tested; 32 and 128 GB are CI only.
- The firmware has to be on the eMMC. With the firmware on an SD card the
  script stops, because it then sees two SD/eMMC disks.
- Writing the firmware's whole image replaces LCKFB's stock system, which
  will not start again until LCKFB's firmware is written back.
- To update the firmware later, under an installed Windows, use "UEFI
  firmware, keep the partitions". The whole image would erase the partition
  table.
- With LCKFB's DSI screen attached, the firmware uses it instead of HDMI,
  and Windows shows its picture there in portrait (landscape with
  wddm-mali). To install over HDMI, unplug the screen's ribbon with the
  power off.
- Keep a USB keyboard at hand for WinPE and the first setup.

### Radxa ROCK 4D

- No eMMC: the firmware is in SPI NOR and Windows goes on the NVMe drive.
- Needs edk2-rk3576 0.5.0 or later: older releases have no ACPI for this
  board and cannot start Windows.
- The deploy script installs to the eMMC only. Use
  [Maskrom Studio](https://github.com/gahingwoo/maskrom-studio) for this
  board: it puts Windows on the NVMe drive from an SD card.
- No Wi-Fi or Bluetooth under Windows (AIC8800D80, no driver on `main`).
  Use Ethernet.

### JLCLab (LCKFB) TaishanPi 1M (RK3566)

Board-tested on Windows 11 23H2 (22631). Step by step, with the CPU clock setting, Wi-Fi
firmware and which image to use: [boards/tspi1m-windows.md](boards/tspi1m-windows.md).

- The eMMC is 16 GB. The script keeps the two firmware partitions and takes
  the rest. Windows 11 24H2 (26100) and later are allowed on this board.
- If the script finds no free space, the eMMC's GPT still ends at 16 MiB:
  run `sgdisk -e` on the eMMC from Linux, then retry.
- The USB 2.0 Type-A port: on 24H2 and later the stick's
  `woa-drivers-24h2\rkcp0d20-ehci` is enough. On 22H2/23H2 it needs
  worproject's `usbehci_nointerlocked`, which this project does not ship.
  To add it to your stick, run on your PC (it says what it downloads, from
  where, and asks first):
  - Windows, elevated: `powershell -ExecutionPolicy Bypass -File
    tools\woa-deploy\ehci-3rdparty.ps1 -Stick E:`
  - Linux: `bash tools/woa-deploy/ehci-3rdparty.sh /media/you/WINPE`
    (needs wimtools and libhivex-bin)

  WinPE then sees the stick in that port, and the deploy script asks before
  it adds the driver to Windows. Without it, use the USB 3 port.

### JLCLab (LCKFB) TaishanPi 4M (RK3588)

Installed with 23H2 (22631) by the deploy script, then upgraded to 26H2
(26300), where the drivers are board-tested. Firmware, drivers and status:
[boards/tspi4m-windows.md](boards/tspi4m-windows.md).

- The deploy script takes the 4M's eMMC layout (firmware in the first 64 MiB
  partition). It also allows Windows 11 24H2 and later on RK3588; an
  install of those with this script was not tried.
- Only one Type-A port works in WinPE. Without a keyboard: put the
  `install.wim` index on the first line of `woa-deploy\AUTODEPLOY.txt` on the
  stick, and WinPE installs by itself.
- After the first boot: `install.cmd /online tspi4m` from the driver package.

## Other RK3588 boards

For users: [Install Windows on an RK3588 board](../install-rk3588.md). Its
stick is another one than the one above. `drivers.yml` builds it from the driver
package: [tools/woa-deploy/rk3588](../../tools/woa-deploy/rk3588), and
[tools/woadisk](../../tools/woadisk) for the disks.

**Why its own stick.** Our RK3576 SD driver binds the RK3588's SD slot and
refuses it. WinPE needs `rk3xnvme11` in place of `stornvme` there. And the RK3588
can start a WinPE of 24H2, whose DISM matches the Windows it installs and in
which the USB 2.0 ports work.

**The firmware.** An edk2-rk3588 image has the loader at sector 64, the FIT at
sector 2048 and the UEFI variables at 0x7C0000, all below 8 MiB. `woadisk`
looks for these on every disk:

| Found | Then |
|---|---|
| loader, FIT and UEFI in it | kept, with the partitions that begin below 8 MiB. Windows starts behind them, at 16 MiB or later |
| nothing | the whole disk is used, Windows starts at 16 MiB |
| a loader without the rest (U-Boot of a Linux) | erased: the running UEFI did not come from this disk |
| anything else, or a partition of more than 128 MiB on top of the firmware | refused |

It writes only the partition table, reads the first 8 MiB again and puts
them back if a byte differs. `diskpart clean` would erase the loader.

**The drivers.** The list `rk3588-base` of
[drivers.tsv](../../tools/rk3576-drivers/drivers.tsv), for a Windows that is not
running:

| Driver | On an unknown board |
|---|---|
| `dwcsdhc` (eMMC), `wp-dwcmshc` (SD), `rk3xgpio`, `rk3xi2c`, `pl330dma`, `rkohci`, `rkcp0d20-ehci` | blocks of the SoC, the same registers on every board |
| `dwc_eqos` (Ethernet) | the same; the PHY's delays come from the firmware's table |
| `rk3xnvme11` | uses only the registers of the drive itself |
| Not in it: audio, touch, Wi-Fi, Bluetooth, USB-C, keys, LEDs, HDMI IN | wiring of one board |

`stornvme` and `storahci` are switched off: both hang Windows on this SoC with a
drive on them. So a SATA drive is just not there. GPU, video and NPU drivers come
with `/online rk3588` after the first start, because it checks the firmware first
and has a way back.

**No 23H2 first.** 24H2 and later run on this SoC. The TaishanPi 4M got 23H2
first only because that was the image the script had been tried with; on 23H2 its
USB 2.0 ports do not work.

**No updates in the first setup.** `oobe-updates.cmd` keeps Windows from looking for updates
while its setup pages run, and `oobe-back.ps1` takes those values out again at the first
sign-in. Windows Update itself is not changed.

**USB drives** are not offered: we have not started Windows from one.
`deploy-rk3588.cmd /usb` offers them.

**Without a keyboard:** `AUTODEPLOY.txt` beside `deploy-rk3588.cmd` on the stick,
with the edition's index and `nvme`, `sd` or `emmc`, for example `6 nvme`. It
installs without asking.

If it does not boot: [troubleshooting](troubleshooting.md).
