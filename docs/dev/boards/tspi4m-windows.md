# Windows on the JLCLab (LCKFB) TaishanPi 4M

English | [简体中文](tspi4m-windows.zh-CN.md)

For users: [Windows on the TaishanPi 4M](../../boards/tspi4m-windows.md).

Windows 11 on the TaishanPi 4M (RK3588), on its eMMC, from release 0.8.0
on. Tested on Windows 11 IoT Enterprise 26H2 (26300). The NPU runs
language models with charsiu; other AI programs cannot use it.

## You need

- The 4M UEFI firmware
  [edk2-rk3588 v1.1-tspi4m.2](https://github.com/gahingwoo/edk2-rk3588/releases)
  (a pre-release) on the eMMC. v1.1-tspi4m.1 works too, without the options
  named under [Firmware options](#firmware-options).
- Windows 11 23H2 (22631) or later. The NPU driver follows the build:
  rknpu (KMDF) on 23H2, rknpumcdm (MCDM, in Task Manager) on 24H2 and later.
- Test signing on (`bcdedit /set testsigning on`).

## Install the drivers

From the driver package of
[release 0.9.0](https://github.com/gahingwoo/woa-rockchip/releases)
or later (`rockchip-drivers-arm64-<version>.zip`), as administrator, with a
network, then restart:

    install.cmd /online tspi4m

It also downloads the GPU firmware (`mali_csffw.bin`) and the Wi-Fi and
Bluetooth firmware (RTL8852B) from linux-firmware.

## Firmware options

Device Manager > Rockchip Platform Configuration > ACPI / Device Tree. In
v1.1-tspi4m.1 there are only the NPU and video decoder options; the others need
newer firmware. Without their option the NPU and video drivers do nothing.

| Option | What it gives Windows |
|---|---|
| NPU (experimental), NPU Clock | the NPU, at 750 MHz or 1 GHz |
| Video decoder (experimental) | hardware decoding |
| Video encoder (experimental) | the [H.264 and HEVC encoder](../../video-encoder.md) |
| eMMC HS200 in Windows (experimental) | a faster eMMC. Back up the eMMC first. If Windows does not start or shows disk errors, turn it off again |
| Hardware watchdog (experimental) | a reset about 3 minutes after Windows hangs |

## Status

[Status](../status.md); its source is `docs/dev/status.toml`.

## Maintainer notes

The driver package has board id `tspi4m`. It does not install our
`dwcmshc`, `rk3xspi`, `rk3xi2sbus`, `csaudiork3x` or `es8323` there: they
drive the RK3576 blocks and share IDs with worproject's drivers
([drivers.md](../drivers.md#rk3588-boards-with-worprojects-drivers)).
