# Install Windows on an RK3588 board

English | [简体中文](install-rk3588.zh-CN.md)

Windows 11 24H2 or later on an eMMC, an SD card or an NVMe drive, with a USB
stick. For RK3588 and RK3588S boards that our
[firmware](https://github.com/gahingwoo/edk2-rk3588/releases/latest) has an
image for: ROCK 5A, 5B, 5B+ and 5 ITX, Orange Pi 5, 5 Plus and 5 Pro, NanoPC-T6
and [more](https://github.com/gahingwoo/edk2-rk3588#ready-images-for-windows).

The drivers on the stick are the ones we run on the TaishanPi 4M, the only RK3588
board we have. On another board you are the first, or nearly.

**Installing erases the whole disk you choose.** Take out the disks you do not
need.

## You need

- The board with a heatsink, a monitor on HDMI, a USB keyboard.
- A USB stick of 16 GB or more. It is erased.
- A disk of 32 GB or more for Windows: eMMC, SD card or NVMe. Not SATA and not
  USB: Windows' SATA driver hangs on this chip.
- A Windows 11 **ARM64** ISO, version 24H2 or later, for example
  [from Microsoft](https://www.microsoft.com/software-download/windows11arm64).
- `woa-rk3588-installer-<version>.img.xz` from the
  [latest release](https://github.com/gahingwoo/woa-rockchip/releases/latest).

## 1. The firmware

Save the firmware that is on the board now, and learn how your board enters
MaskROM mode: that is your way back. Then
[write the image for your board](https://github.com/gahingwoo/edk2-rk3588#3-flash-the-firmware),
into the SPI flash if the board has one, else onto the eMMC or an SD card.

*It worked when* the board shows its logo with a bar, and Esc opens the setup.

## 2. The stick

The same on Windows, macOS and Linux:

1. Write `woa-rk3588-installer-<version>.img.xz` to the stick with
   [balenaEtcher](https://etcher.balena.io/) or
   [Raspberry Pi Imager](https://www.raspberrypi.com/software/) (*Use custom*,
   no extra settings). It need not be unpacked.
2. Take the stick out and put it in again.
3. Open the ISO with a double click. Copy the file `install.wim` from its folder
   `sources` onto the drive `WINDOWS`.
4. Eject the stick.

*It worked when* the stick shows two drives, `WINPE` with some folders and
`WINDOWS` with `install.wim` in it. `install.esd` is fine too.

## 3. Install

1. Put the stick into a USB 3 port, the disk for Windows in its slot, and switch
   the board on. Press Esc, open *Boot Manager* and choose the stick.
2. Wait about a minute. The list of the Windows editions appears. Type the
   index of the one you want, for example that of Windows 11 Pro.
3. The list of the disks appears, with size and model. Type the number of
   the one for Windows.
4. Read what it says about this disk, then type `ERASE`.
5. Wait, 5 to 40 minutes. An SD card is the slowest.

*It worked when* it says `DONE`. Type `wpeutil shutdown` and take the stick out.

If the firmware is on the disk you chose, it stays there. If the installer finds
only parts of a firmware, it refuses the disk. The boot loader of another
system, such as the Linux on a new eMMC, is erased.

## 4. The first start

1. Switch the board on. If it does not start Windows, press Esc and choose the
   disk in *Boot Manager*.
2. The first start takes up to 15 minutes, with a restart. Then set Windows up. It
   can be done without a network.

*It worked when* the desktop shows "Test Mode" at the bottom right. That is
normal: our drivers are test-signed.

## 5. The graphics, video and NPU drivers

With a network, in a Command Prompt opened as administrator:

    C:\rockchip-drivers\install.cmd /online rk3588
    shutdown /r /t 0

*It worked when* Device Manager shows "Mali-G610" under display adapters.

No network? The Ethernet port of the RK3588 itself has its driver already. For a
network chip on PCIe, use a USB network adapter or the chip maker's driver.

## If something goes wrong

| What you see | Do this |
|---|---|
| The stick does not start | Another USB port. In the setup, *ACPI / Device Tree*, *Config Table Mode* has to be ACPI or Both |
| "The stick is not there" | Another USB port, and restart |
| The NVMe drive is not in the list | Setup, *ACPI / Device Tree*: *NVMe in Windows* on Enabled |
| "parts of a firmware are on it" | The installer cannot tell what it would destroy. Save what you need from this disk and clear it from Linux |
| "DISM could not write the image" | Copy `install.wim` onto the stick again, or use another stick |
| Windows shows a blue screen | It stays there for you to take a photo |
| Windows worked, and is black after step 5 | [Turn the graphics driver off](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.md#6-if-the-screen-stays-black) |

Tell us how it went, also when it worked:
[open an issue](https://github.com/gahingwoo/woa-rockchip/issues/new) with the
board, the kind of disk, the Windows build and the folder `woa-deploy` of the
stick (`deploy.log` and `report`). It holds no names or passwords, but
serial numbers of the disks.

## The way back

- The drivers of step 5: `C:\rockchip-drivers\install.cmd /uninstall rk3588`,
  then restart.
- Windows: erase the disk, or install another system over it. The installer
  changed nothing else.
- The firmware: write the one you saved in step 1.

How the installer decides, for developers:
[install details](dev/INSTALL.md#other-rk3588-boards).
