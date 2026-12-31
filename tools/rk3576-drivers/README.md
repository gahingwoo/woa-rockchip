# Rockchip Windows driver package

English | [简体中文](README.zh-CN.md)

Every Windows driver for the RK3576 boards and the TaishanPi 1M and 4M in one
zip, `rockchip-drivers-arm64-<version>.zip` (the same file also has its old
name, `rk3576-drivers-arm64-<version>.zip`), with one version and one install
script. Maskrom Studio installs it for the chosen board. Get it from the
[latest release](https://github.com/gahingwoo/woa-rockchip/releases/latest)
(the [`ci` pre-release](https://github.com/gahingwoo/woa-rockchip/releases/tag/ci)
has the untested build of `main`).

## What is in it

`drivers.tsv` says which driver goes onto which board. In short:

- The RK3576 boards: eMMC, SD/SDIO, GPIO, I2C, DMA, Ethernet, SPI, video decoder
  (VDPU383), SARADC keys, 40-pin UART, LEDs, audio (SAI bus, ES8388 codec,
  HDMI and codec endpoints), the no-driver devices (`rk3576-null`: RK806,
  pin controller, RTC, UART2, PCIe DBI), GPU (maliwddm) and NPU (rknpu).
- JLCLab (LCKFB) TaishanPi 3M: also the GT9271 touch screen and Bluetooth.
- CM5-IO and ROCK 4D: also the RK806 power button. ROCK 4D: the HAT EEPROM.
- CM5-IO and ROCK 4D on Windows 10 only: NVMe (`rk3xnvme`; the inbox
  stornvme faults there). Windows 10 installs also remove `stornvme.inf` from
  both DriverDatabase entries for `PCI\CC_010802` (`win10-nvme.cmd W:\`
  offline, the SYSTEM task online), see
  [its README](../../drivers/storage/rk3xnvme/README.md). A tool that runs
  DISM itself instead of `install.cmd` runs `win10-nvme.cmd W:\` after it.
- TaishanPi 4M: NVMe (`rk3xnvme11`, the same driver for Windows 11; the inbox
  stornvme hangs Windows there and is disabled). Offline it is
  `win10-nvme.cmd W:\ tspi4m`.
- TaishanPi 3M and CM5-IO: Wi-Fi, with the lower filter `bwlsdflt.sys`:
  `bcmwlwdi` (WDI) on Windows 10, `bcmwlwifi` (WiFiCx) on Windows 11 up to
  23H2.
- TaishanPi 3M and CM5-IO: Bluetooth (`bcm4345bt`).
- JLCLab (LCKFB) TaishanPi 1M (RK3566, `tspi1m`): the same but SPI, the
  40-pin UART, the video decoder and the NPU; its own touch screen (`ft5x06`),
  backlight (`gp7101`) and codec (`rk809codec`), the power button, Wi-Fi and
  Bluetooth (BCM43430), and on 24H2 and later the USB 2.0 port
  (`rkcp0d20-ehci`).
- JLCLab (LCKFB) TaishanPi 4M (RK3588, `tspi4m`), Windows 11: eMMC, GPIO,
  I2C, DMA, Ethernet, the GT9271 touch screen, the USB 2.0 ports on 24H2 and
  later (`rkcp0d20-ehci`) and USB 1.1 devices on them (`rkohci`), HDMI IN as a camera (`rk3xhdmirx`), the RTL8852BE
  Wi-Fi (`rtw8852bewifi`), the video decoders (`vdpu383`), DisplayPort
  hot-plug on USB-C (`rkusbcpd`), the GPU
  (maliwddm, Mali-G610) and the NPU: `rknpu-kmdf` (rknpu, KMDF) below
  24H2, `rknpumcdm` (MCDM) from 24H2; both bind RKCP3588, so the build
  picks one. `rk3576-null` names the debug UART, the PCIe registers and the
  pin controller. SD card
  and audio are worproject's RK3588 builds from their v0.2 release,
  unchanged (`wp-dwcmshc`, `wp-rk3xi2sbus`, `wp-csaudiork3x`, `wp-es8323`):
  ours of the same name drive the RK3576 blocks. Also the Recovery key
  (`rk3xsaradc`, as the power button) and the status LED (`rkled`). Only with
  `/optional`: the experimental [video encoder](../../docs/video-encoder.md)
  (`rkvenc`).
- TaishanPi 3M: also `rkvenc` for the RK3576's encoder (H.264). On the CM5-IO
  and the ROCK 4D it comes with `/optional`.
- TaishanPi 3M and CM5-IO: also `rkusbcpd`, monitors on USB-C and the port's
  5 V, for firmware that declares the port ("USB-C DisplayPort" on).
- Any other RK3576 board with firmware built from edk2-rk3576 (`rk3576`):
  the drivers of the chip, see [below](#any-other-rk3576-board).
- Any other RK3588 or RK3588S board (`rk3588`): the GPU, the video decoders,
  the NPU and the USB 2.0 ports, see [below](#any-other-rk3588-board).

Windows 10 (19041 to 19045) and Windows 11 get the drivers for their
build: on Windows 10, Ethernet is `dwc_eqos10` (NetAdapterCx 2.0) instead of
`dwc_eqos`. `install.cmd` names any driver that has no build for the
target's Windows yet.

A driver whose device the firmware does not publish binds nothing.
The packages are test-signed; `certs\` holds the signers.

## Install

Test signing must be on (`bcdedit /set testsigning on`).

Into a running Windows, from an administrator prompt, then restart:

    install.cmd /online rock4d
    shutdown /r /t 0

It first checks that the computer has the chip of that board, by its cores and
its interrupt controller, and changes nothing when it has another one.

Restart soon, and until then do not disable, enable or restart a device, the
graphics adapter above all: Windows would swap its driver under the running
desktop, and the shutdown can hang.

This stages the drivers (`pnputil /add-driver`, never `/install`: nothing
starts now) and marks the devices with no driver or an older one for
reinstall at the next boot, including devices that are not present now
(they reinstall when they come back). It never marks the SD/eMMC hosts
(dwcsdhc, dwcmshc), which Windows may run from, nor the Ethernet adapter
unless it has no driver. For the SD/eMMC hosts it points the service's
ImagePath at the new package's `.sys` in the DriverStore instead, so every
device of the service loads the new image at the next boot. It does that
only when the new INF is the old one with a new DriverVer; otherwise the
new driver comes in with an offline install. The log has the command to
undo it from WinPE. While no device is bound to the new package, do not
delete it from the DriverStore (`pnputil /delete-driver`): the service runs
from it.

Two minutes after that restart a SYSTEM task (`rk3576-drivers-verify`)
checks that every marked device took its new driver, and every other
present device the package matches (one may come back under another
instance ID after the restart), and that `sc qc` shows the SD/eMMC host
services on their new image. A device that did not is
marked once more and needs one more restart: the task restarts Windows by
itself only when nobody is signed in, and otherwise says so (a message, a
notice at sign-in, the Application event log). Then it removes itself. Its
log is `%ProgramData%\RK3576\drivers\verify-bound.log`.

Updating from a package before 0.6.1 also leaves the old audio devices
(`CSAUDIO\RK&CLTR\0` and the like) behind, and Windows numbers the new
endpoints after them ("Microphone (4- Rockchip I2S Audio (WDM))"). The same
task removes the old non-present instances and their endpoints and
renumbers the names; they show at the next restart.

The console shows each driver and what to do next; every device, service and
file is in the log it names at the end. To see all of it without changing anything:

    powershell -ExecutionPolicy Bypass -File install-online.ps1 -Board rock4d -Plan

Into a Windows that is not running (from WinPE, `W:` holds `W:\Windows`):

    install.cmd W:\ cm5io

DISM puts the packages into the image's DriverStore. Whether it moves an
existing SD/eMMC host service to the new image has not been checked on a
board: after the first boot, `install.cmd /online <board>` points it there
if it is not (and does nothing if it is), and removes the old audio
devices (see above).

The board is `tspi3m`, `cm5io`, `rock4d`, `tspi1m` or `tspi4m`; `rk3576` for
any other RK3576 board and `rk3588` for any other RK3588 board.

## Any other RK3576 board

For a board whose firmware is built from
[edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576#from-a-new-board-to-windows-or-linux).
Windows 10 (19041 and later) or Windows 11 up to 23H2.

    install.cmd /online rk3576
    install.cmd W:\ rk3576

The first line is for the running Windows: it checks ARM64, administrator
rights, Secure Boot, test signing and that the firmware describes the GPU
(`ACPI\RKCP7402`). If something is missing it says what to do and changes
nothing. The second is for WinPE, where it checks nothing of the board: a new
Windows needs the eMMC, SD and NVMe drivers before its first start.

| Installed | Works when the firmware describes |
|---|---|
| eMMC, SD and SDIO, GPIO, I2C, DMA, SPI, Ethernet, video decoder, GPU, display, NPU | the block; the shared tables do |
| NVMe on Windows 10 (`rk3xnvme`) | PCIe |
| audio over HDMI, ES8388 codec (`es8323`) | the audio bus; the codec on its I2C bus |
| keys on the ADC, headphone detect (`rk3xsaradc`), 40-pin UART, LEDs (`rkled`) | the board's own table for it |
| power button of the RK806 (`rk806pwrkey`) | `PwrKey.asl` |
| USB-C with a FUSB302 (`rkusbcpd`): DisplayPort, 5 V | the FUSB302 as `RKCP7302` |
| H.264 encoder (`rkvenc`, experimental) | `Venc.asl` |

A driver without its device waits and changes nothing. A device that already
has somebody else's driver keeps it. Left out, because they
belong to one board's own circuit: Wi-Fi and Bluetooth modules, touch screens,
the HAT EEPROM. USB works with the drivers of Windows.

## Any other RK3588 board

For an Orange Pi 5, ROCK 5B, NanoPC-T6 and so on with Windows 11. We
test the GPU driver only on the TaishanPi 4M. The firmware must describe the GPU:
[which firmware, and how](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.md).
From an administrator prompt, with a network (it downloads the GPU's
firmware):

    install.cmd /online rk3588
    shutdown /r /t 0

It first checks ARM64, Windows 11, administrator rights, Secure Boot, test
signing, the GPU's device and that no other GPU driver is on it. If something
is missing it says what to do and changes nothing. To remove what it
installed, and only that, use the same package:

    install.cmd /uninstall rk3588
    shutdown /r /t 0

Save your work first and restart at once. The graphics driver goes away under
the running desktop, so this shutdown can hang: if "Restarting" stays for more
than ten minutes, press RESET or switch the power off and on.

| Installed | Device | Needs |
|---|---|---|
| `maliwddm` | GPU, `RKCP7410` | the GPU in the firmware |
| `vdpu383` | video decoders, `RKCP0381` and `RKCP0981` | the firmware's video decoder option |
| `rknpumcdm` (24H2 and later) or `rknpu-kmdf` | NPU, `RKCP3588` | the firmware's NPU option |
| `rkcp0d20-ehci` (24H2 and later) | USB 2.0 ports, `RKCP0D20` | |
| `rkohci` | USB 1.1 keyboards and mice on those ports, `RKCP0D21` | |

Without its option a driver waits; it installs by itself when the device
appears. A USB port that already has worproject's driver keeps it.

Into a Windows that is not running, from WinPE:

    install.cmd W:\ rk3588
    install.cmd W:\ rk3588 /base

The first adds the same drivers, and those a new Windows needs to start: eMMC, SD
card, NVMe, GPIO, I2C, DMA and Ethernet. The second adds only these and the
USB 2.0 ports, and switches Windows' SATA driver off, which hangs on this chip. The
[installer](../../docs/install-rk3588.md) uses it. Neither looks at the board.

In a running Windows everything else is left out on purpose:

- SD, eMMC, Ethernet, I2C, GPIO, DMA and audio: most of these boards already
  run worproject's
  [drivers](https://github.com/worproject/Rockchip-Windows-Drivers). Two
  drivers for one device replace each other, and Windows may be running from
  that disk.
- Touch, Wi-Fi, Bluetooth, USB-C, HDMI IN, keys and LEDs: they depend on the
  chips and pins of our boards.

Without a GPU temperature from the firmware the driver keeps the firmware's
GPU clock by itself. A message says so two minutes after the restart (not on
Windows Home); it is in `%ProgramData%\RK3576\drivers\verify-bound.log` too.

## A firmware without the GPU

For `rk3588` and `rk3576`, when the install says "The firmware does not describe
the GPU" and there is no firmware for your board that does. Newer firmware with
the GPU in it is still the better way; the table can stay when it comes, since
it hides itself then.

    install.cmd /online rk3588 /gputable
    shutdown /r /t 0

(or `rk3576`). The RK3588's table has the GPU and the video
decoder, the RK3576's the GPU; `/nogpu` and `/novideo` leave one out. What the firmware has itself is never
in the table. Besides the drivers this puts an ACPI table with the GPU into
`System32\acpitabl.dat`, which Windows loads at its start. The table also gives
the GPU power. When that does not work there is no GPU, and the rest runs as
before. The install stops and changes nothing when

- the chip is not the one of the board id, or does not have all its eight cores,
- the firmware has the GPU already, or another device uses its registers,
- there is an `acpitabl.dat` that is not from this package,
- test signing is off, Secure Boot is on, or hibernation is on
  (`powercfg /h off`; leave it off while the table is there).

It says this first, and asks before it changes anything (`/yes` answers that):

- The table does not set the GPU's voltage, and nothing in it resets the board
  when the chip gets too hot. **Fit a heatsink.** A reset the firmware has armed stays.
- When the firmware runs no temperature sensor, as the edk2-rk3588 releases, the
  RK3588's GPU stays near 297 MHz: the desktop runs at 60 frames a second, 3D at
  about half the speed. With one the driver goes up to 750 MHz, which needs
  750 mV from the firmware.
- Hibernation and fast startup must stay off while the table is there.

What no table gives an RK3588 board: the NPU, whose supply is a regulator of
the board, and USB 1.1 devices on the USB 2.0 ports (keyboard, mouse). They
need [our firmware](https://github.com/gahingwoo/edk2-rk3588/releases/latest).

Two minutes after the restart `verify-bound.log` says whether the GPU came from
the firmware or from the table. To take the table out:

    install.cmd /uninstall rk3588
    shutdown /r /t 0

`/uninstall rk3588` also removes the drivers, `/uninstall rk3576` only the
table. A file that is not the one written is left alone.

**Windows does not start with it:** switch the power off and on until Automatic
Repair opens. Troubleshoot > Advanced options > Command Prompt, find the drive
of Windows (here `C:`), then restart:

    del C:\Windows\System32\acpitabl.dat

Sources and the reasons: [`tools/gpu-table`](../gpu-table/rk3576-gpu.asl).

## From another program

A program that has asked its user already adds `/window`:

    install.cmd /online rk3588 /gputable /window
    install.cmd /online rk3588 /keep /window
    install.cmd /uninstall rk3588 /window

Only for `rk3588` and `rk3576`, as administrator. It asks nothing, turns hibernation off for
the table and test signing on when they are the only things in the way, and ends
with one line, `##result ` and JSON:

    ##result {"format":1,"board":"rk3588","state":"refused","codes":["other_table"],"table":["gpu","video"]}

| `state` | Exit | |
|---|---|---|
| `done` | 0 | restart Windows |
| `restart` | 4 | test signing is on from the next start. Nothing was installed: restart, then the same again |
| `refused` | 1 to 3 | nothing was changed. `codes` says why |
| `failed` | 1 | a step failed: `/uninstall` takes out what is in |

`codes`: `wrong_chip`, `chip_unsure`, `not_arm64`, `not_admin`, `windows_old`, `secure_boot`,
`test_signing`, `no_gpu`, `other_gpu_driver`, `other_table`, `registers_used`,
`registers_unknown`, `hibernation`, `table_not_needed`, `clock`, `gpu_firmware`, `step_failed`,
`no_record`. The names stay; new ones may come. `/keep` is for a newer package: a table of
ours that is in place stays with its parts, and none comes by itself. `"interface": 1` in
`manifest.json` says that a package knows all this.

## Wi-Fi firmware and Bluetooth patchram

The Broadcom firmware may not be redistributed, so it is not in the
package. `install-firmware.ps1` takes it from a USB stick (its top folder or a
folder `brcm`), else downloads it from pinned commits (GitHub, then jsDelivr),
checks its SHA-256 and writes it to `System32\drivers\brcm`; files already there are
kept. It also fetches the Bluetooth patchram (`BCM4345C5.hcd`,
`BCM4362A2.hcd`); without it the controller runs its ROM firmware.
`install.cmd` runs it when it installs `bcmwlwdi`, `bcmwlwifi` or `bcm4345bt`: online always,
offline when PowerShell and a network are there (a plain WinPE has neither).
Otherwise run it after the first boot, as administrator, then restart:

    powershell -ExecutionPolicy Bypass -File install-firmware.ps1 -Chip 43456   (TaishanPi 3M)
    powershell -ExecutionPolicy Bypass -File install-firmware.ps1 -Chip 43752   (CM5-IO)
    powershell -ExecutionPolicy Bypass -File install-firmware.ps1 -Chip 43430   (TaishanPi 1M)

`woa-wifi-fix.ps1` finds out why Wi-Fi does not work, fetches what is missing,
restarts the Wi-Fi device and checks the result; its parameters and exit codes
are at its top. Right-click it and choose *Run with PowerShell*.

TaishanPi 4M: `install.cmd` also runs `install-gpu-firmware.ps1`
(`mali_csffw.bin`, the Mali-G610's firmware, into `System32\drivers`) and
`drivers\rtw8852bewifi\install-firmware.ps1` (the RTL8852B files into
`System32\drivers\rtw89`) and `drivers\rtkbtusb\install-firmware.ps1` (the
Bluetooth patch into `System32\drivers\rtl_bt`), all from a pinned
linux-firmware commit, the same way.

Windows PowerShell is x86 on Windows 10 on Arm; the script then writes
through `Sysnative`, so the files reach the real `System32`.

A copy is in `drivers\bcmwlwdi` and `drivers\bcmwlwifi` too, for tools that stage only the driver
folders (Maskrom Studio's first boot runs it from there). The INF does not
list it, so the catalog and DISM or pnputil ignore it.

## Windows 10 board check (ROCK 4D)

Not run on a ROCK 4D yet. After `install.cmd W:\ rock4d` into a 19045
image (or `/online` plus a restart):

1. `pnputil /enum-devices /problem` lists no RK3576 device (code 10, 31, 39).
2. `Get-PnpDevice -PresentOnly | ? Status -ne OK` is empty apart from devices
   with no driver on purpose.
3. NVMe: the disk is on `rk3xnvme`, not stornvme; copy a few GB to it and
   back without a bugcheck.
4. Ethernet (`dwc_eqos10`): DHCP address, ping the gateway.
5. Power button (`rk806pwrkey`) does what Power Options says; LEDs
   (`rkled`) blink; `tools\eeprom` reads the HAT EEPROM (`rkeeprom`).
6. HDMI audio and the codec play; SARADC keys and headphone detect work;
   `vdpu383test` decodes; the 40-pin UART and SPI samples run.
7. Front USB ports and Bluetooth (in-box drivers): a keyboard works, a phone
   pairs.

Keep `AutoReboot=0` and a rescue Windows for the first boot, so a bugcheck
stays readable.

## Building it

`.github/workflows/drivers.yml` builds and signs this repository's drivers
from the same commit (`build-woa.ps1`), takes maliwddm and rknpu from the
latest successful builds of wddm-mali and woa-rockchip-npu (rknpumcdm from
the same run), worproject's v0.2 release by SHA-256, and runs
`assemble.py`, which fails if a driver Windows 10 gets asks for more than
KMDF 1.31 (a warning for the GPU and NPU). `test_assemble.py` tests it; the workflow also plans an
online install of each board on a Windows runner, and `test_online.ps1`
runs the follow-up check against made-up devices. `rk3576` is also staged on a
Windows on ARM runner, `rk3588` installed
and uninstalled there, both without the hardware.
