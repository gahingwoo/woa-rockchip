# Windows on the TaishanPi 4M

English | [简体中文](tspi4m-windows.zh-CN.md)

JLCLab (LCKFB) TaishanPi 4M: RK3588. Tested with Windows 11 26H2 (build
26300) on the eMMC. The [NPU](../npu.md) runs
language models; other AI programs cannot use it.

## Status

[What works](../status.md), last column.

With driver packages before 0.9.0 the Wi-Fi driver causes a blue screen on
Windows build 26100 (24H2).

![Edge on the TaishanPi 4M: a 4K H.264 film, and media-internals naming D3D11VideoDecoder, the hardware decoder](../imgs/tspi4m-win11-video-decoder.png)

## Install

1. Write the `tspi-4m` image of the
   [newest firmware](https://github.com/gahingwoo/edk2-rk3588/releases/latest) to the eMMC.
2. Follow [Install Windows](../INSTALL.md) with Windows 11 23H2. Only one
   USB-A port works in the installer. Without a keyboard: write the number of
   the Windows edition into `woa-deploy\AUTODEPLOY.txt` on the stick, and it
   installs by itself. **It then erases the eMMC without asking.**
3. Install the [driver package](../update.md) with the board id `tspi4m`,
   with a network cable in.
4. Upgrade to 26H2: on 23H2 the USB 2.0 ports do not work, and a keyboard
   works only in the lower blue port. As administrator, once, because the
   board has no TPM:

       reg add HKLM\SYSTEM\Setup\MoSetup /v AllowUpgradesWithUnsupportedTPMOrCPU /t REG_DWORD /d 1 /f

   Then open an official 26H2 ARM64 image and run its `setup.exe`.
5. Install the driver package once more: 26H2 uses other drivers for the NPU
   and the USB 2.0 ports.

## Firmware options

Setup, *Device Manager > Rockchip Platform Configuration > ACPI / Device
Tree*. Those marked * need firmware newer than v1.1-tspi4m.1.

| Option | Default | Turn it on for |
|---|---|---|
| NPU (experimental) | on | the [NPU](../npu.md) |
| NPU Clock * | 1 GHz | 750 MHz runs cooler |
| Video decoder (experimental) | on since v1.1-tspi4m.3 | [video playback](../video.md) on the chip |
| Video encoder (experimental) * | on since v1.1-tspi4m.3 | the [video encoder](../video-encoder.md) |
| CPU Frequency Scaling | off | lower CPU clocks when idle. In v1.1-tspi4m.1 they can get stuck until a restart |
| eMMC HS200 in Windows (experimental) * | off | an eMMC about three times as fast. Back it up first; if Windows does not start, turn this off |
| Hardware watchdog (experimental) * | off | a restart about 3 minutes after Windows hangs |

Which drivers are used and why: [details](../dev/boards/tspi4m-windows.md).
