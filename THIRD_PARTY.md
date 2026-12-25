# Third-party code

English | [简体中文](THIRD_PARTY.zh-CN.md)

`build/` and most of `drivers/` come from
[worproject/Rockchip-Windows-Drivers](https://github.com/worproject/Rockchip-Windows-Drivers),
the Windows on Arm drivers for RK3588, imported at commit `e00e70d`
(2025-03-18). The import commit carries them unmodified; every RK3576 change
after it is a separate commit, so `git log -- <driver>` shows exactly what was
changed and why.

Each driver keeps its own licence and copyright lines. The texts are in
[LICENSES.txt](LICENSES.txt), which goes into the packages with this file.

| Path | Author | Licence |
|---|---|---|
| `drivers/gpio/rk3xgpio` | CoolStar | Apache-2.0 (`LICENSE.txt`) |
| `drivers/i2c/rk3xi2c` | CoolStar | Apache-2.0 (`LICENSE.txt`) |
| `drivers/dma/pl330dma` | CoolStar | Apache-2.0 (`LICENSE.txt`) |
| `drivers/audio/rk3xi2sbus` | CoolStar | Apache-2.0 (`LICENSE.txt`) |
| `drivers/audio/codecs/es8323` | CoolStar | Apache-2.0 (`LICENSE.txt`) |
| `drivers/audio/csaudiork3x` | Microsoft "Simple Audio Sample", CoolStar | The sample is MS-PL ([Windows-driver-samples](https://github.com/microsoft/Windows-driver-samples), audio/simpleaudiosample). No licence is stated for CoolStar's changes |
| `drivers/net/dwc_eqos` | Doug Cook | MIT upstream (`LICENSE`); distributed here as GPL-2.0-only (`LICENSING.md`) |
| `drivers/sd/dwcmshc` | Mario Bălănică, Microsoft sample | MIT upstream (SPDX headers); distributed here as GPL-2.0-only (`LICENSING.md`) |
| `drivers/sd/dwcsdhc` | Microsoft sdhc sample, Greg Garbern, Mario Bălănică | The sample is MS-PL (Windows-driver-samples, sd/miniport/sdhc). No licence is stated for the changes by worproject. It includes `rk_emmc_soc.h`, `rk_soc.h` and `rk_soc_km.h`, written here, GPL-2.0-or-later OR MS-PL |
| `drivers/sd/rk_sip_sdmmc_lib` | Mario Bălănică | MIT (SPDX headers) |
| `drivers/lib/arm_smc_lib` | ARM Limited, Microsoft | BSD (file headers) |
| `drivers/shared`, `drivers/include` | Mario Bălănică, Microsoft, NXP, DataCore | MIT / BSD-3-Clause (file headers); `pl330dma.h` as the pl330dma driver. The `rk_*.h` headers and `cx_padded.h` were written here: GPL-2.0-only, `rk_soc.h` and `rk_soc_km.h` GPL-2.0-or-later OR MS-PL |

Not from worproject. The vendor code is dual licensed; the option used is named:

| Path | Author | Licence |
|---|---|---|
| `drivers/video/vdpu383/lib/vdpu383_cabac.c` | Rockchip Electronics (MPP) | Apache-2.0 OR MIT (file header) |
| `drivers/video/vdpu383/lib/vdpu383_h264.c`, register layouts | ported from Rockchip MPP, mpp/hal/rkdec | Apache-2.0 OR MIT, used as MIT; the file as a whole, with the changes made here, is GPL-2.0-only (file header) |
| `drivers/video/vdpu383/lib/vdpu383_hevc.c`, register and buffer layouts | ported from Rockchip MPP, mpp/hal/rkdec/h265d | Apache-2.0 OR MIT, used as MIT; the file is GPL-2.0-only (file header) |
| `drivers/video/vdpu383/lib/vdpu383_hevc_cabac.c`, the HEVC CABAC table | Rockchip MPP, hal_h265d_com.c | Apache-2.0 OR MIT, used as MIT (file header) |
| `drivers/video/vdpu383/lib/vdpu381_h264.c`, `vdpu381_hevc.c`, the RK3588 decoder's registers | ported from mainline Linux rkvdec (rkvdec-vdpu381-h264.c, rkvdec-vdpu381-hevc.c, rkvdec-hevc-common.c) | GPL-2.0-only (file headers). Some register values follow MPP's hal_h265d_vdpu34x.c, which is Apache-2.0 only and of which no code is copied |
| `drivers/video/vdpu383/lib/vdpu381_vp9.c`, the compressed header reader | ported from Rockchip MPP, mpp/codec/dec/vp9 | Apache-2.0 OR MIT, used as MIT; the file is GPL-2.0-only (file header). Its register values follow MPP's hal_vp9d_vdpu34x.c and hal_vp9d_com.c, Apache-2.0 only, of which no code is copied |
| `drivers/video/vdpu383/lib/vdpu383_vp9.c`, register values and buffer handling | ported from Rockchip MPP, mpp/hal/rkdec/vp9d/hal_vp9d_vdpu383.c | Apache-2.0 OR MIT, used as MIT; the file is GPL-2.0-only (file header). The bit layouts of its packers follow MPP's hal_vp9d_com.c, which is Apache-2.0 only and of which no code is copied |
| `drivers/video/vdpu383/lib/vdpu383_vp9_probs.c`, the VP9 probability tables | mainline Linux drivers/media/v4l2-core/v4l2-vp9.c, Collabora (values from libvpx) | GPL-2.0 (file header) |
| `drivers/video/vdpu383/lib/vdpu383_av1.c`, register values, global record and buffer handling | ported from Rockchip MPP, mpp/hal/rkdec/av1d/hal_av1d_vdpu383.c and hal_av1d_com.c, and the derivations of mpp/codec/dec/av1 | Apache-2.0 OR MIT, used as MIT; the file is GPL-2.0-only (file header) |
| `drivers/video/vdpu383/lib/vdpu383_av1_cdf.c`, the default CDF tables | Rockchip MPP, hal_av1d_com.c g_av1d_default_prob | Apache-2.0 OR MIT, used as MIT; the file is GPL-2.0-only (file header) |
| `drivers/video/vdpu383/lib/vpu981_av1.c`, `vpu981_av1_regs.h`, `vpu981_av1_cdf.h`, the RK3588 AV1 decoder's registers, film grain and buffer handling | ported from mainline Linux drivers/media/platform/verisilicon (rockchip_vpu981_hw_av1_dec.c, rockchip_vpu981_regs.h, rockchip_av1_filmgrain.c, rockchip_av1_entropymode.h), Collabora | GPL-2.0-only (file headers) |
| `drivers/video/vdpu383/lib/vpu981_av1_cdf.c`, the AV1 default CDF tables | mainline Linux rockchip_av1_entropymode.c, Alliance for Open Media | BSD-2-Clause (file header) |
| `drivers/video/vdpu383/warmup.c`, warm-up data and sequence | Rockchip Electronics, vendor kernel mpp_hack_rk3576.c | GPL-2.0+ OR MIT, used as GPL-2.0; the file is GPL-2.0-only (file header) |
| `drivers/video/rk3xhdmirx/hdmirx_regs.h`, the HDMI RX register layout | mainline Linux drivers/media/platform/synopsys/hdmirx/snps_hdmirx.h, Rockchip Electronics | GPL-2.0 (file header) |
| `drivers/video/rk3xhdmirx/hw.c`, the capture path | ported from mainline Linux drivers/media/platform/synopsys/hdmirx, Collabora and Rockchip Electronics | GPL-2.0 (file header) |
| `drivers/usb/rkusbcpd/udphy.c`, the USBDP PHY | from edk2-rk3588 UsbDpPhyDxe, ported from U-Boot phy-rockchip-usbdp.c, Rockchip Electronics, Mario Bălănică | GPL-2.0-or-later, used as GPL-2.0 (file header) |
| `drivers/usb/rkusbcpd/usbpd_dp.h`, `typec_map.h` | edk2-rk3588, written by the author of this repository | BSD-2-Clause-Patent (file headers) |
| `drivers/video/rkvenc`, the RK3588 encoder's register values for H.264 and HEVC, start and error sequences | based on "media: rockchip: Add a VEPU580 stateless H.264/HEVC encoder driver for the RK3588", Arun Iyengar, linux-media, 2026-11-10 | GPL-2.0 (file headers) |
| `tools/rkvenctest/rfc`, two files of that series for a test, unchanged | Arun Iyengar | GPL-2.0 (file headers) |

`dwcsdhc` and `csaudiork3x` come from MS-PL samples, and MS-PL and GPL-2.0
code cannot be combined. `es8323` also has two files (`spb.c`, `spb.h`) with
Microsoft's sample copyright line and no licence statement.

Code written for this repository is GPL-2.0-only (see [LICENSE](LICENSE)), or
GPL-2.0-or-later where the file says so, as `tools/rkvencmft` does. A file
of ours inside a driver under another licence is GPL-2.0-or-later OR that
licence, and the driver uses it under the second.
As a special exception, the copyright holder of that code permits linking it
with the static libraries of Microsoft's Windows Driver Kit
(`WificxTLVGenParse.lib`, `TLVGeneratorParser.lib` and the like) and
distributing the result.
Where a ported driver's licence allows it, the driver is distributed here
under GPL-2.0-only: `dwc_eqos` and `dwcmshc`, both MIT upstream. Their
upstream notices are kept, and each has a `LICENSING.md` saying so.

The rest stay under their own licences, and changes made here to them are
made under that licence:

- **The Apache-2.0 drivers.** Apache-2.0 code cannot be combined with
  GPL-2.0-only code, so those drivers and every change to them stay
  Apache-2.0. `es8388_*.c` in `es8323` are GPL-2.0-or-later OR Apache-2.0.
- **The shared libraries and headers** (`drivers/shared`, `drivers/include`,
  `drivers/lib`, `rk_sip_sdmmc_lib`). They stay permissive because the
  Apache-2.0 drivers build against them too.
- **`dwcsdhc` and `csaudiork3x`.** They stay under the MS-PL of the samples
  they come from. `dmabuffer.h` in `csaudiork3x`, written here, is
  GPL-2.0-or-later OR MS-PL.

Each driver is built as its own binary, so the repository only distributes
them side by side.

## Code followed from other projects

`drivers/net/bcmwlsdio` (the BCM43456 Wi-Fi driver) is written here, under
GPL-2.0-only. Its chip and protocol files follow OpenBSD's `bwfm`
(Copyright Broadcom Corporation and Patrick Wildt, ISC licence), whose
notice is kept in `bwl_regs.h`; Linux brcmfmac (ISC) was used to check it.
See the driver's `LICENSING.md`.

`drivers/net/rtw8852be` (the RTL8852BE Wi-Fi driver) is GPL-2.0-only. Its
MAC, PHY, RF calibration and PCIe parts are ported from Linux `rtw89`
(Copyright Realtek Corporation, GPL-2.0 OR BSD-3-Clause), register values
and firmware file layouts included; each file's header names its sources.
The files in `drivers/net/rtw8852be/rtw89` are rtw89's own
(`rtw8852b_rfk.c`, its tables, and the definitions they use), copied by
`tools/rtwregs/rtw89rfk.py` with the changes that script lists; they keep
Realtek's copyright and stay GPL-2.0 OR BSD-3-Clause, except
`rtw89_compat.h` and `rtw89_bridge.h`, which are ours (GPL-2.0-only).

## In the packages, built elsewhere

The driver package takes these from other places. `manifest.json` in the
package names the commit or release of each.

| In the package | From | Licence |
|---|---|---|
| `wp-dwcmshc`, `wp-rk3xi2sbus`, `wp-csaudiork3x`, `wp-es8323`, `certs/worproject.cer` | worproject's release v0.2, unchanged | as the rows of the same name above |
| `maliwddm`, `malivop` | [wddm-mali](https://github.com/gahingwoo/wddm-mali) | GPL-2.0; its DLLs contain Mesa (MIT). `malicl_arm64.dll` also contains LLVM, Clang and libclc (Apache-2.0 with LLVM exceptions), SPIRV-Tools (Apache-2.0) and SPIRV-LLVM-Translator (NCSA), so it goes out as a whole under GPL-3.0-or-later. `OpenCL.dll` is the Khronos ICD loader (Apache-2.0). See its THIRD_PARTY.md |
| `rknpu`, `rknpu-kmdf`, `rknpumcdm` | [woa-rockchip-npu](https://github.com/gahingwoo/woa-rockchip-npu) | GPL-2.0-only |
| `RK3576/npu` in the tools bundle | woa-rockchip-npu and [charsiu](https://github.com/gahingwoo/charsiu) | GPL-2.0-only; Arm optimized-routines, used as MIT; the texts are in `RK3576/npu/licenses`. The programs hold the MinGW-w64 and LLVM runtimes ([LICENSES.txt](LICENSES.txt)) |

The source of the GPL parts is in these repositories, at the commits
`manifest.json` and the tools' `VERSION.txt` name.

The WinPE image is Microsoft's Windows PE from the Windows ADK add-on, under
the ADK's licence terms, with the drivers, scripts and tools of this
repository added. The media has these licence files in `woa-licenses`.

`drivers/video/rkvdisplay` is written here from Microsoft's documentation of
the Indirect Display Driver model, under GPL-2.0-only. Microsoft's
IndirectDisplay sample is MS-PL, which cannot be combined with GPL-2.0: no
code from it is used. The INF has the names any such driver has to give
(`IndirectKmd`, `IddCx0102`).

## Firmware not carried

`drivers/bluetooth/bcm4345bt` needs Broadcom's BCM4345C5 patchram, which is
not in this repository or in any package it builds. Ampak's build for the
AP6256 (armbian/firmware) has no stated licence; Raspberry Pi's BCM43456
build (RPi-Distro/bluez-firmware) is under Cypress's licence, which allows
redistribution in object code for use with Cypress parts. The driver's
`install-firmware.ps1` downloads either on the board, at a pinned commit,
and checks its SHA-256. Microsoft's SerialHCIBus sample (MS-PL) was read for
the BthX interface; no code from it is used, since MS-PL and GPL-2.0 cannot
be combined.

`drivers/net/bcmwlsdio` needs `brcmfmac43456-sdio.bin`, `.txt` (the AP6256
NVRAM) and `.clm_blob`. They are not in this repository either: Armbian's
copies have no stated licence, and Raspberry Pi's build is under a Synaptics
binary licence (object code only, for Synaptics chips). Its
`install-firmware.ps1` downloads them on the board at pinned commits and
checks their SHA-256; docs/dev/wifi.md has the details.

`drivers/net/rtw8852be` needs `rtw89/rtw8852b_fw-2.bin` from linux-firmware
(Realtek, LICENCE.rtlwifi-firmware.txt: binary redistribution without
modification). Its `install-firmware.ps1` downloads it on the board at a
pinned commit and checks its SHA-256.

The RK3588 GPU needs `mali_csffw.bin` from linux-firmware (Arm,
`LICENCE.mali-csffw-vpu`: redistribution of the whole, with a copy of the
licence). `install-gpu-firmware.ps1` downloads it at a pinned commit and
checks its SHA-256.

`drivers/bluetooth/rtkbtusb` needs `rtl_bt/rtl8852bu_fw.bin` and its config
file from linux-firmware, under the same Realtek licence as the Wi-Fi
firmware. Its `install-firmware.ps1` downloads them with the licence text.

## Not imported

- worproject's `drivers/storage_fix/*.sys` and `drivers/usb/usbehci_nointerlocked`: patched
  Microsoft system binaries (`storahci.sys`, `stornvme.sys`, `usbehci.sys`).
  Modified Windows binaries are not redistributable, so no package holds
  them. NVMe works with the inbox `stornvme.sys` on the RK3576 and has our own
  driver (`drivers/storage/rk3xnvme`) on the RK3588. The TaishanPi 1M's
  USB 2.0 Type-A port needs `usbehci_nointerlocked` below Windows 11 24H2: `tools/woa-deploy/ehci-3rdparty.ps1` and
  `tools/woa-deploy/ehci-3rdparty.sh` download it from worproject's release
  on the user's machine. The `storage_fix` readme and registry file are kept
  for reference.
