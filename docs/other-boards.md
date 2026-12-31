# Other RK3588 and RK3576 boards

English | [简体中文](other-boards.zh-CN.md)

Boards that we do not have, and which of their parts there is a driver for.
Our own five boards: [what works](status.md). How to begin:
[two ways to use the drivers](../README.md#another-rk3588-board-two-ways-to-use-the-drivers).

## Install by hand on another RK3588 board

Windows 11 24H2 or later is running on the board
([our installer](install-rk3588.md) puts it there), and you have a way to write
your old firmware back if you flash ours.

1. Only for everyday use: [flash our firmware for your board](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.md#2-get-the-firmware-for-your-board).
   Without flashing, skip this step.
2. On the board, download `rockchip-drivers-arm64-<version>.zip` from the
   [latest release](https://github.com/gahingwoo/woa-rockchip/releases/latest) and unpack it.
3. Once only: the drivers are test-signed. Secure Boot has to be off in the
   firmware. Open a Command Prompt as administrator, run
   `bcdedit /set testsigning on` and restart.
4. Open a Command Prompt as administrator in the unpacked folder and run one line:

   | You have | Run |
   |---|---|
   | our firmware | `install.cmd /online rk3588` |
   | another firmware, nothing flashed | `install.cmd /online rk3588 /gputable` |

   Without flashing run `powercfg /h off` first, and leave it so: hibernation
   and fast startup have to stay off.

5. Restart Windows.

The installer checks the board first, and without flashing it says what to
expect and asks. `install.cmd /uninstall rk3588` takes everything out again. You
can change to our firmware later: Windows stays. We ran both ways on the
TaishanPi 4M only.

## RK3588 and RK3588S

The drivers are made for the chip, not for one board. "Driver" below means: the part is
in the chip or on the board, and there is a driver for it. This is read from the
firmware and the drivers. We have run them on the TaishanPi 4M only, and a user
runs the graphics driver on an Orange Pi 5 Pro. Try it and
[tell us](https://github.com/gahingwoo/wddm-mali/issues/new?template=board_report.yml).

| Board | Chip | GPU, 3D | Video decoder | NPU | USB 2.0 | Ethernet |
|---|---|---|---|---|---|---|
| Radxa ROCK 5B | RK3588 | driver | driver | driver | driver | the network chip maker's driver |
| Radxa ROCK 5B+ | RK3588 | driver | driver | driver | driver | the network chip maker's driver |
| Radxa ROCK 5 ITX | RK3588 | driver | driver | driver | driver | the network chip maker's driver |
| Radxa ROCK 5A | RK3588S | driver | driver | driver | driver | worproject's driver |
| Orange Pi 5 | RK3588S | driver | driver | driver | driver | worproject's driver |
| Orange Pi 5 Plus | RK3588 | driver | driver | driver | driver | the network chip maker's driver |
| Orange Pi 5 Pro | RK3588S | driver | driver | driver | driver | none yet: Motorcomm YT6801, its Windows driver is for x64 only |
| FriendlyELEC NanoPC-T6 | RK3588 | driver | driver | driver | driver | the network chip maker's driver |
| FriendlyELEC NanoPi M6 | RK3588S | driver | driver | driver | driver | worproject's driver |
| FriendlyELEC NanoPi R6C | RK3588S | driver | driver | driver | driver | worproject's driver |
| FriendlyELEC NanoPi R6S | RK3588S | driver | driver | driver | driver | worproject's driver |
| FriendlyELEC CM3588 NAS | RK3588 | driver | driver | - | driver | the network chip maker's driver |
| Firefly ROC-RK3588S-PC | RK3588S | driver | driver | driver | driver | worproject's driver |
| Firefly AIO-3588Q | RK3588 | driver | driver | - | driver | worproject's driver |
| Firefly ITX-3588J | RK3588 | driver | driver | - | driver | worproject's driver |
| StationPC Station M3 | RK3588S | driver | driver | driver | driver | worproject's driver |
| ameriDroid Indiedroid Nova | RK3588S | driver | driver | driver | driver | the network chip maker's driver |
| Khadas Edge2 | RK3588S | driver | driver | - | driver | no port |
| Mixtile Blade 3 | RK3588 | driver | driver | - | driver | the network chip maker's driver |
| Fydetab Duo | RK3588S | driver | driver | - | driver | no port |
| Hinlink H88K | RK3588 | driver | driver | - | driver | worproject's driver |
| Mekotronics R58X | RK3588 | driver | driver | - | driver | worproject's driver |
| Mekotronics R58 Mini | RK3588 | driver | driver | - | driver | worproject's driver |
| BuzzTV PowerStation 6 | RK3588 | driver | driver | - | driver | worproject's driver |

- [Our firmware](https://github.com/gahingwoo/edk2-rk3588/releases/latest) has all
  of it switched on, one image for each board of this table. The USB 2.0 ports
  need Windows 11 24H2 or later: [step by step](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.md).
- You want to keep the firmware you have, and it knows no GPU? The GPU and the
  video decoder also work [with a table of the driver package](../tools/rk3576-drivers/README.md#a-firmware-without-the-gpu),
  more slowly and without the NPU.
- USB 3 uses the driver of Windows. So does NVMe, but on the RK3588 Windows can
  freeze with its own NVMe driver; [our installer](install-rk3588.md) brings ours. SATA drives do not work on this chip: worproject
  lists that Windows hangs at the start with its own SATA driver. SD cards and the eMMC use
  [worproject's](https://github.com/worproject/Rockchip-Windows-Drivers).
- Not in the list, but with an RK3588? It needs a
  [firmware port](https://github.com/edk2-porting/edk2-rk3588) first, then the
  same drivers fit.

## RK3576

The same drivers fit every RK3576. What these boards miss is firmware: Windows
needs UEFI firmware made for the board, and today
[ours](https://github.com/gahingwoo/edk2-rk3576) is for the CM5-IO, the TaishanPi 3M and the ROCK 4D. Do not flash the
firmware of another board: its voltages and pins differ.

| Board | GPU, 3D | Video decoder and encoder | NPU | eMMC, SD card | Ethernet |
|---|---|---|---|---|---|
| 100ASK DshanPi A1 | driver | driver | driver | driver: eMMC, SD | driver |
| Anbernic RG Vita Pro | driver | driver | driver | driver: eMMC, SD | - |
| ArmSoM Sige5 | driver | driver | driver | driver: eMMC, SD | driver |
| Firefly ROC-RK3576-PC | driver | driver | driver | driver: eMMC, SD | driver |
| FriendlyELEC NanoPi M5 | driver | driver | driver | driver: SD | driver |
| FriendlyELEC NanoPi R76S | driver | driver | driver | driver: eMMC, SD | the network chip maker's driver |
| Khadas Edge-2L | driver | driver | driver | driver: eMMC | not checked |
| Luckfox Omni3576 | driver | driver | driver | driver: eMMC, SD | not checked |
| Vicharak Axon Lite | driver | driver | driver | driver: eMMC, SD | driver |

- What is on each board is read from its description in mainline Linux. As far as we know,
  none of these boards has run Windows with our drivers yet.
- Windows 11 23H2 at most. UFS storage has no driver here.
- You have such a board and can use a serial console? We help with the port:
  [tell us](https://github.com/gahingwoo/wddm-mali/issues/new?template=board_report.yml).
