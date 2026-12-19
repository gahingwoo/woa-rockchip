# Windows on the JLCLab (LCKFB) TaishanPi 4M

English | [简体中文](tspi4m-windows.zh-CN.md)

Windows 11 on the TaishanPi 4M (RK3588), on its eMMC. Not a release yet:
this is the board-test path. Tested on Windows 11 IoT Enterprise 26H2
(26300).

## You need

- The 4M UEFI firmware from
  [gahingwoo/edk2-rk3588](https://github.com/gahingwoo/edk2-rk3588) on the
  eMMC. There is no release yet. HDMI IN needs firmware built from master on
  2026-12-19 or later.
- Windows 11 23H2 (22631) or later. The NPU driver follows the build:
  rknpu (KMDF) on 23H2, rknpumcdm (MCDM, in Task Manager) on 24H2 and later.
- Test signing on (`bcdedit /set testsigning on`).

## Install the drivers

From the driver package (`rk3576-drivers-arm64-<version>.zip`, the
[`ci` pre-release](https://github.com/gahingwoo/woa-rockchip/releases/tag/ci)
until a release has the 4M), as administrator, with a network, then
restart:

    install.cmd /online tspi4m

It also downloads the GPU firmware (`mali_csffw.bin`) and the Wi-Fi
firmware (RTL8852B) from linux-firmware.

## Status

board-tested: seen working on this board. not tried: in the package, not
run here.

| Feature | Driver | Status | Note |
|---|---|---|---|
| eMMC (boot disk) | dwcsdhc | board-tested | |
| SD card | worproject dwcmshc | board-tested | ours refuses the RK3588 slot |
| Ethernet | dwc_eqos | board-tested | |
| USB 3 ports | inbox usbxhci | board-tested | |
| USB 2.0 ports | inbox usbehci, rkohci | board-tested | rkohci: keyboards, mice and other USB 1.1 devices |
| Wi-Fi | rtw8852bewifi | board-tested | RTL8852BE card in the M.2 E-key slot |
| Touch (10.1in DSI screen) | gt9271 | board-tested | |
| GPIO, I2C, DMA | rk3xgpio, rk3xi2c, pl330dma | board-tested | the touch and audio run on them |
| GPU | [wddm-mali](https://github.com/gahingwoo/wddm-mali) (Mali-G610) | board-tested | |
| NPU, 24H2 and later | [woa-rockchip-npu](https://github.com/gahingwoo/woa-rockchip-npu) rknpumcdm | board-tested | Task Manager lists it |
| NPU, 23H2 | woa-rockchip-npu rknpu (KMDF) | not tried | the same driver ran on this board on 26H2 |
| HDMI audio, headphone jack | worproject rk3xi2sbus, csaudiork3x, es8323 | board-tested | |
| Recovery key | rk3xsaradc | board-tested | power button (System Power Down) |
| Status LED | rkled | board-tested | heartbeat |
| HDMI IN | [rk3xhdmirx](../../drivers/video/rk3xhdmirx) | board-tested | a camera in OBS, ffmpeg and Edge: 1080p60 and 2160p30; not the Camera app yet (needs D3D11 video in the GPU driver); no 4K60, no interlaced sources, no audio |
| Bluetooth, video decoder | none | | |

## Maintainer notes

The driver package has board id `tspi4m`. It does not install our
`dwcmshc`, `rk3xspi`, `rk3xi2sbus`, `csaudiork3x` or `es8323` there: they
drive the RK3576 blocks and share IDs with worproject's drivers
([drivers.md](../drivers.md#rk3588-boards-with-worprojects-drivers)).
