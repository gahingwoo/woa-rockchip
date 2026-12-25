# rkvdisplay: a virtual display

English | [简体中文](README.zh-CN.md)

A screen without a monitor, for remote desktop programs (RustDesk, Sunshine
and others that show the real desktop) and for boards that run without a
monitor. One virtual monitor, 800x600 to 2560x1440 at 60 Hz. Windows 10 2004
and later on ARM64. It is off until you switch it on, and it is not part of
the driver package's `install.cmd`.

This version only makes the screen exist: the driver takes every picture and
drops it. The remote desktop program reads the desktop from Windows as usual.
Windows' own Remote Desktop does not need this driver.

## Install

Take `rkvdisplay-signed-arm64` from the "Virtual display" workflow and
unpack it on the board. In PowerShell as administrator, in that folder:

```powershell
Import-Certificate signer.cer -CertStoreLocation Cert:\LocalMachine\Root
Import-Certificate signer.cer -CertStoreLocation Cert:\LocalMachine\TrustedPublisher
.\rkvdisplay.exe install
```

To update, run the same three lines with the new package. The settings stay.

## Use

```powershell
.\rkvdisplay.exe on 1920x1080    # on, now and after every start
.\rkvdisplay.exe auto            # on only while no real monitor is connected
.\rkvdisplay.exe off
.\rkvdisplay.exe status
.\rkvdisplay.exe modes           # the sizes
```

`auto` is the one for a board that sometimes gets a monitor: 1.5 s after a
real monitor comes, the virtual one goes and Windows moves the windows over;
3 s after the last real one is gone, it is back. A built-in panel is a real
monitor.

With `on`, the virtual monitor is there next to a real one, as an extended
desktop. `on` run on the desktop keeps the real one the main display. Over
SSH it cannot do that: run `rkvdisplay main real` on the desktop once, or set
it in Settings, Display. Windows remembers it. `main virtual` is the opposite.

After a start of Windows, the virtual monitor waits up to 10 s for a real
one, so that the sign-in screen and the taskbar are not on a screen nobody
sees.

## Remove

```powershell
.\rkvdisplay.exe remove
Get-ChildItem Cert:\LocalMachine\Root, Cert:\LocalMachine\TrustedPublisher |
    Where-Object Subject -eq 'CN=woa-rockchip rkvdisplay test signing' | Remove-Item
```

## If something goes wrong

- **The desktop is on the virtual display and I cannot see it.** Win+P, then
  the arrow keys and Enter to choose another layout, or `rkvdisplay off` over
  SSH. Without either: hold the power button, wait, and use `auto` from then
  on.
- **`auto` never switches it on.** `status` shows how many real monitors
  Windows has. Without a GPU driver, Windows always shows one, the firmware's
  screen: use `on` there.
- **The virtual display is black.** After a first sign-in Windows shows a full
  screen page on the main display and black on the others: finish or close
  that page. A locked screen does the same.
- **"because the GPU failed".** Five errors within a minute on the GPU, and
  the driver asks Windows to draw this desktop on the CPU instead. Five more,
  and it unplugs the virtual monitor. `rkvdisplay on` starts over.
  `rkvdisplay render cpu` chooses the CPU from the start.

## How it works

An [Indirect Display Driver](https://learn.microsoft.com/windows-hardware/drivers/display/indirect-display-driver-model-overview)
in user mode, in a host process of its own, on the device `ROOT\RKVDISPLAY`
that the tool creates. IddCx 1.4 interface.

| File | What it does |
|---|---|
| `driver.cpp` | adapter, modes, requests of the tool |
| `control.cpp` | settings; one thread that plugs the monitor in and out |
| `swapchain.cpp` | Direct3D device, takes and drops the pictures |
| `policy.h` | when the monitor is there, what follows errors (host-tested) |
| `modes.c` | CVT reduced blanking timings and the EDID (host-tested) |

- **With maliwddm.** Windows draws the virtual desktop on the GPU driver (the
  render adapter); our driver only opens the finished picture there. It names
  the first hardware adapter DXGI has before it plugs the monitor in, and
  again when the GPU was restarted. maliwddm's own outputs, its VOP and its
  mode sets are not involved.
- **Errors.** A swap chain that cannot be set up is always given back with
  `STATUS_GRAPHICS_INDIRECT_DISPLAY_ABANDON_SWAPCHAIN`: any other answer makes
  IddCx end the driver.
- **EDID.** Manufacturer `RKV`, not registered with the UEFI Forum. The
  preferred size is in the product code, so Windows remembers a layout for
  each size and a new size takes effect at once.

The settings are `REG_DWORD` values in the device's `Device Parameters`:
`Mode` (0 off, 1 on, 2 auto), `Width`, `Height`, `Render` (0 GPU, 1 CPU). The
driver reads them when it starts and when the tool tells it to.

Tests: `tools/rkvdisplay/tests/run.sh` on Linux;
[test.ps1](../../../tools/rkvdisplay/test.ps1) on Windows, over SSH too. CI
installs, uses and removes the driver on a Windows on ARM runner, without a
GPU (54 pictures a second at 1920x1080, Windows 11 build 26200).
**Not tested on a board yet**, and not on Windows 10.
