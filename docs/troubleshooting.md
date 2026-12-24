# Troubleshooting Windows

English | [简体中文](troubleshooting.zh-CN.md)

Firmware problems (MaskROM, flashing, settings) are on edk2-rk3576's
[troubleshooting](https://edk2-rk3576.gahingwoo.com/troubleshooting.html). To
collect data from Windows, see [debugging](dev/debugging.md).

## White page in the first setup

Driver packages 0.8.0 and 0.8.1 can stop the first setup at a white or black
page; 0.8.3 fixes it.

With firmware 0.7.0 or later: restart, choose "no graphics driver, once" in
the [list of systems](https://edk2-rk3576.gahingwoo.com/choose-system.html),
finish the setup, then [update the drivers](INSTALL.md#updating-the-drivers).

With an older firmware:

1. Connect a USB keyboard and press RESET on the board.
2. At the first setup page press Shift+F10 and run this. If it asks for a
   restart, run `shutdown /r /t 0`.

       pnputil /disable-device "ACPI\RKCP7402\0"

3. Finish the setup. The picture is slower for now.
4. Unpack the [driver package](https://github.com/gahingwoo/woa-rockchip/releases) 0.8.3 or later. In that folder, in a
   Command Prompt opened as administrator:

       install.cmd /online <board>
       pnputil /enable-device "ACPI\RKCP7402\0"
       shutdown /r /t 0

`RKCP7402` is the GPU of the CM5-IO, the TaishanPi 3M and the ROCK 4D.

If the board also has Armbian, that is easier. Start Armbian and run:

    curl -fsSLO https://raw.githubusercontent.com/gahingwoo/woa-rockchip/main/tools/armbian/windows-gpu-off.sh
    sudo bash windows-gpu-off.sh

It switches the graphics driver of Windows off by renaming one file. Restart,
choose Windows, finish the setup, then do step 4 without the `enable-device`
line: the new driver package switches the graphics on again.

## Blue recovery screen

Windows shows "Recovery" or "Automatic Repair" on a blue screen when it could
not start several times.

1. Write down the error code and the file name on the screen.
2. Restart. In the firmware's
   [list of systems](https://edk2-rk3576.gahingwoo.com/choose-system.html)
   choose "no graphics driver, once" (firmware 0.7.0 or later).
3. If Windows starts, [update the drivers](INSTALL.md#updating-the-drivers).
4. If it does not, your files are still on the disk. Copy them with Armbian on
   the same board, or on the TaishanPi 3M from a PC in
   [USB disk mode](https://edk2-rk3576.gahingwoo.com/dev/usb-disk-mode.html).
   Then open an [issue](https://github.com/gahingwoo/woa-rockchip/issues)
   with the code from step 1.

Do not choose "Reset this PC": it removes the drivers the board needs to start.

## The RECOVERY key switches Windows off

On the TaishanPi 3M, RECOVERY is the power button. With firmware 0.7.0 or
later only when held for 4 seconds; a short press does nothing. With an older
firmware, to make it do nothing, run as administrator:

    powercfg /setacvalueindex scheme_current sub_buttons pbuttonaction 0
    powercfg /setactive scheme_current

With 3 instead of 0 it shuts down again.

## INACCESSIBLE_BOOT_DEVICE (0x7B)

With second parameter `0xC0000034`, Windows found no driver for its boot
disk. The deploy script handles the three causes seen so far; if Windows was
installed some other way, check them:

- `dwcsdhc` must be boot-start. DISM only installs a boot-start driver
  offline; it merely stages the others.
- `sdstor` must be boot-start. It ships demand-start, and DISM does not
  change that the way Setup would.
- `sdbus` must be disabled. The eMMC's `_CID` is `PNP0D40`, sdbus matches
  it, and once PnP has bound the controller to sdbus it keeps that binding.
  If it already has, delete `HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP0D40`
  and its entry under the `{a0a588a4-...}` class key.

## "The computer restarted unexpectedly"

A crashed first boot interrupted the specialize pass.

1. Press Shift+F10.
2. Open `regedit`.
3. Set `HKLM\SYSTEM\Setup\Status\ChildCompletion\setup.exe` to 3.
4. Close regedit and click OK.

## Shutdown takes minutes

Fast Startup is on: it hibernates, and the hibernation path through the
eMMC driver hits a WHEA error. Run `powercfg /h off`. The deploy script and
`net-debug.cmd` already do this.

## The clock is wrong after every boot

The JLCLab (LCKFB) TaishanPi 3M's RTC holds no valid time.

1. Set
   `HKLM\SYSTEM\CurrentControlSet\Control\TimeZoneInformation\RealTimeIsUniversal`
   to 1 (REG_DWORD), so Windows reads the firmware's clock as UTC.
2. Set the Windows Time service to start automatically.
3. Keep a network cable in: the firmware sets its clock over NTP at boot.

Until the clock is right, `pnputil` refuses a driver signed after the time
the board believes it is ("not within its validity period"); run
`w32tm /resync /force` first.

## Windows Setup does not see the eMMC

Expected: Setup has no driver for the eMMC controller. Install with the
WinPE stick ([install](INSTALL.md)).

## The WinPE stick made with Ventoy does not start

Do not use Ventoy for this image: its UDF driver stopped with a synchronous
exception. Write the image directly.

## The deploy script stops before writing

- "more than one SD/eMMC disk": take the SD card out, and keep the firmware
  on the eMMC, not on a card.
- The first partition is not the firmware: write the firmware's whole image
  to the eMMC first.
- The image is refused: it is not ARM64, or its build is newer than 25999
  (24H2 and later cannot run).

## No sound after reinstalling an audio driver

Check the default playback device in the taskbar's sound menu
([drivers](drivers.md#replacing-a-driver-that-is-already-bound-and-running)).
