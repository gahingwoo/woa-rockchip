# Something is wrong

English | [简体中文](troubleshooting.zh-CN.md)

| What you see | Do this |
|---|---|
| The first setup of Windows stops at a white page | [The way out](#white-page-in-the-first-setup) |
| The first setup of Windows stops at a black screen, 4K monitor | Install with driver package 0.9.2 or later. To finish a setup that stopped, use a 1080p monitor, then install the package |
| The touch keyboard stops answering | [Install driver package](update.md) 0.8.3 or later and restart |
| The installer stops: "exactly one SD/eMMC disk" | Take the SD card out. The firmware has to be on the eMMC, not on a card |
| Neither the stick nor Windows starts, TaishanPi 1M | Firmware setup, *RK356x Platform Configuration*: set *System Table Selection* to ACPI |
| Windows does not start and says INACCESSIBLE_BOOT_DEVICE | Start the WinPE stick and run `E:\woa-deploy\add-drivers.cmd`. Nothing is erased |
| Blue screen or freeze at the start, TaishanPi 4M | Take the Wi-Fi card and the NVMe drive out, start, and install driver package 0.9.0 or later. More: [Wi-Fi](wifi-bluetooth.md), [NVMe](nvme.md) |
| Black screen after a driver update | Wait two minutes, switch the power off and on. CM5-IO, TaishanPi 3M, ROCK 4D: the next start uses a simpler mode by itself. TaishanPi 4M: [turn the driver off](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.md#6-if-the-screen-stays-black) |
| A driver is refused: "not within its validity period" | The clock is wrong. Connect a network cable and run `w32tm /resync /force` as administrator, then install again |
| Device Manager shows a device without a driver | Run `install.cmd /online <board>` from the [driver package](update.md) again and restart |
| No Wi-Fi in the taskbar | CM5-IO, TaishanPi 3M: [turn it on in the firmware](wifi-bluetooth.md#turn-it-on). The ROCK 4D has none |
| No sound | Choose the output again in the taskbar's sound menu |
| Windows switches off when you press RECOVERY, TaishanPi 3M | The key is the power button: [change what it does](#the-recovery-key-switches-windows-off) |
| Shutting down takes minutes or ends in a blue screen | Run `powercfg /h off` as administrator |
| The board restarts under load, or gets slower and slower | It is too hot: fit a heatsink or a fan. TaishanPi 1M: also set *CPU Clock* to 1416 MHz in the firmware setup |

Still wrong? Open an [issue](https://github.com/gahingwoo/woa-rockchip/issues/new)
with the board, the Windows build (`winver`), the firmware version and the
version of the driver package.

Before Windows starts, flashing, firmware settings:
[firmware help](https://edk2-rk3576.gahingwoo.com/troubleshooting.html).
Causes and rarer problems: [for developers](dev/troubleshooting.md).

## White page in the first setup

Seen on the TaishanPi 3M with driver packages 0.8.0 and 0.8.1; 0.8.3 fixes it.

1. Connect a USB keyboard and press RESET on the board.
2. At the first setup page press Shift+F10 and run this. If it asks for a
   restart, run `shutdown /r /t 0`.

       pnputil /disable-device "ACPI\RKCP7402\0"

3. Finish the setup. The picture is slower for now.
4. Unpack the [driver package](update.md) 0.8.3 or later. In that folder, in a
   Command Prompt opened as administrator:

       install.cmd /online <board>
       pnputil /enable-device "ACPI\RKCP7402\0"
       shutdown /r /t 0

Run the last line at once, with everything saved. Switching the graphics off
or on while Windows runs can make the next shutdown hang: if "Restarting"
stays for more than ten minutes, press RESET.

`RKCP7402` is the GPU of the CM5-IO, the TaishanPi 3M and the ROCK 4D.

If the board also has Armbian, that is easier. Start Armbian and run:

    curl -fsSLO https://raw.githubusercontent.com/gahingwoo/woa-rockchip/main/tools/armbian/windows-gpu-off.sh
    sudo bash windows-gpu-off.sh

It switches the graphics driver of Windows off by renaming one file. Restart,
choose Windows, finish the setup, then do step 4 without the `enable-device`
line: the new driver package switches the graphics on again.

## The RECOVERY key switches Windows off

On the TaishanPi 3M a press on RECOVERY is a press on the power button. To
make it do nothing, run as administrator:

    powercfg /setacvalueindex scheme_current sub_buttons pbuttonaction 0
    powercfg /setactive scheme_current

With 3 instead of 0 it shuts down again.

## The clock is wrong after every boot

The TaishanPi 3M has no battery for its clock. Leave a network cable in: the
firmware then sets the time at every start. If the time is off by your time
zone, run this once as administrator:

    reg add HKLM\SYSTEM\CurrentControlSet\Control\TimeZoneInformation /v RealTimeIsUniversal /t REG_DWORD /d 1 /f

## Windows does not start after `install.cmd /online`

Start a WinPE that sees the disk and run, with the letter of the Windows drive:

    W:\ProgramData\RK3576\drivers\undo-storage.cmd W:

It puts the old storage drivers back. Then restart. For NVMe on the TaishanPi
4M the WinPE needs `rk3xnvme11`.
