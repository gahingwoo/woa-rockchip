# Windows on the JLCLab (LCKFB) TaishanPi 4M

English | [简体中文](tspi4m-windows.zh-CN.md)

Windows 11 on the TaishanPi 4M (RK3588), on its eMMC, from release 0.8.0
on. Tested on Windows 11 IoT Enterprise 26H2 (26300). The GPU and NPU drivers
are work in progress.

## You need

- The 4M UEFI firmware
  [edk2-rk3588 v1.1-tspi4m.2](https://github.com/gahingwoo/edk2-rk3588/releases/tag/v1.1-tspi4m.2)
  (a pre-release) on the eMMC. v1.1-tspi4m.1 works too, without the options
  named under [Firmware options](#firmware-options). To update it, see
  [the firmware's README](https://github.com/gahingwoo/edk2-rk3588/blob/master/README.md#taishanpi-4m):
  Windows, its files and the firmware settings stay.
- To add an NVMe drive, install this package first: without it Windows 11
  freezes at the boot spinner.
- Windows 11 23H2 (22631) or later. The NPU driver follows the build:
  rknpu (KMDF) on 23H2, rknpumcdm (MCDM, in Task Manager) on 24H2 and later.
- Test signing on (`bcdedit /set testsigning on`).

## Install the drivers

From the driver package of
[release 0.9.0](https://github.com/gahingwoo/woa-rockchip/releases/tag/0.9.0)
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
| Video encoder (experimental) | the [H.264 and HEVC encoder](../video-encoder.md) |
| eMMC HS200 in Windows (experimental) | a faster eMMC. Back up the eMMC first. If Windows does not start or shows disk errors, turn it off again |
| Hardware watchdog (experimental) | a reset about 3 minutes after Windows hangs |

## USB-C devices

With firmware v1.1-tspi4m.2 the USB-C port gives no power to a device you
plug in after Windows has started, unless rkusbcpd is installed (0.9.0 and
later). Without it, plug the device in before power-on, or set *USB-C
DisplayPort* to Disabled in the firmware setup (Device Manager > Rockchip
Platform Configuration > USB/DP Combo PHY).

## Status

board-tested: seen working on this board. not tried: in the package, not
run here.

| Feature | Driver | Status | Note |
|---|---|---|---|
| eMMC (boot disk) | dwcsdhc | board-tested | HS200 (experimental, firmware option, off by default): board-tested, read 44 to 136 MB/s, write 22 to 121 MB/s |
| SD card | worproject dwcmshc | board-tested | ours refuses the RK3588 slot |
| NVMe (PCIe 3.0 slot) | [rk3xnvme11](../../drivers/storage/rk3xnvme) | board-tested | as a data drive. The inbox stornvme freezes Windows at boot; `install.cmd` turns it off |
| Ethernet | dwc_eqos | board-tested | |
| USB 3 ports | inbox usbxhci | board-tested | |
| USB 2.0 ports | rkcp0d20-ehci (inbox usbehci), rkohci | board-tested | Windows 24H2 and later, release 0.9.0 and later. rkohci: keyboards, mice and other USB 1.1 devices. On 23H2, keyboards and mice work only in the lower blue USB port |
| Wi-Fi | rtw8852bewifi | board-tested | RTL8852BE card in the M.2 E-key slot |
| Touch (10.1in DSI screen) | gt9271 | board-tested | |
| GPIO, I2C, DMA | rk3xgpio, rk3xi2c, pl330dma | board-tested | the touch and audio run on them |
| GPU | [wddm-mali](https://github.com/gahingwoo/wddm-mali) (Mali-G610) | board-tested, work in progress | |
| Displays: DSI screen, HDMI0, HDMI1 | wddm-mali | board-tested | hot-plug on both HDMI ports; screen and HDMI as an extended desktop (default), touch stays on the screen. 0.9.0 and later: the screen also rotates with a second display on, and Duplicate works with the screen (registry `HdmiDuplicate` 1) |
| DisplayPort over USB-C | wddm-mali | board-tested | off by default (registry `UsbcDp` 1, [settings](https://github.com/gahingwoo/wddm-mali/blob/main/docs/SETTINGS.md)); plug the adapter in before power-on. Hot-plug: `UsbcDp` 2 with [rkusbcpd](../dev/usbc-pd.md) and firmware newer than v1.1-tspi4m.1 |
| NPU, 24H2 and later | [woa-rockchip-npu](https://github.com/gahingwoo/woa-rockchip-npu) rknpumcdm | board-tested, work in progress | Task Manager lists it; three cores. Runs at up to 1 GHz with firmware newer than v1.1-tspi4m.1 (firmware option *NPU Clock*), 750 MHz before; the 0.8.0 and 0.8.1 packages stay at 750 MHz |
| NPU, 23H2 | woa-rockchip-npu rknpu (KMDF) | not tried | the same driver ran on this board on 26H2 |
| HDMI audio, headphone jack | worproject rk3xi2sbus, csaudiork3x, es8323 | board-tested | |
| Recovery key | rk3xsaradc | board-tested | power button (System Power Down) |
| Status LED | rkled | board-tested | heartbeat |
| HDMI IN | [rk3xhdmirx](../../drivers/video/rk3xhdmirx) | board-tested | a camera in OBS, ffmpeg and Edge: 1080p60 and 2160p30; not the Camera app yet (needs D3D11 video in the GPU driver); no 4K60, no interlaced sources, no audio |
| Bluetooth | rtkbtusb (filter under the inbox BthUsb) | board-tested | RTL8852BE card; headset audio, BLE mouse and keyboard; 0.9.0 and later |
| Video decoder | vdpu383, [wddm-mali](https://github.com/gahingwoo/wddm-mali) (D3D11) | board-tested | 0.9.0 and later. Edge, Chrome, ffmpeg: H.264, HEVC Main, VP9 profile 0, and AV1 with firmware newer than v1.1-tspi4m.1; 10-bit with `UmdVideo10Bit` 1. Needs its firmware option. VP9 under 32x32 px decodes in software |
| Video encoder, H.264 and HEVC | [rkvenc](../video-encoder.md) | board-tested, experimental | off by default: firmware option, `/optional` and `encoder.ps1 -On`. ffmpeg uses it. The chip encodes 260 pictures of 1080p a second, 66 of 2160p (HEVC) |
| Hardware watchdog | inbox (firmware WDAT) | board-tested | firmware option, off by default |

## Maintainer notes

The driver package has board id `tspi4m`. It does not install our
`dwcmshc`, `rk3xspi`, `rk3xi2sbus`, `csaudiork3x` or `es8323` there: they
drive the RK3576 blocks and share IDs with worproject's drivers
([drivers.md](../drivers.md#rk3588-boards-with-worprojects-drivers)).
