# 第三方代码

[English](THIRD_PARTY.md) | 简体中文

`build/` 和 `drivers/` 中的大部分来自
[worproject/Rockchip-Windows-Drivers](https://github.com/worproject/Rockchip-Windows-Drivers)，
即 RK3588 的 Windows on Arm 驱动，在 commit `e00e70d`（2025-03-18）导入。
导入 commit 原样带入这些代码，没有改动；之后为 RK3576 做的每处修改都是单独的 commit，所以
`git log -- <driver>` 能准确看出改了什么、为什么改。

每个驱动都保留自己的许可证和版权声明。许可证全文在 [LICENSES.txt](LICENSES.txt)，它和英文版的本文件一起放进各个包。

| 路径 | 作者 | 许可证 |
|---|---|---|
| `drivers/gpio/rk3xgpio` | CoolStar | Apache-2.0（`LICENSE.txt`） |
| `drivers/i2c/rk3xi2c` | CoolStar | Apache-2.0（`LICENSE.txt`） |
| `drivers/dma/pl330dma` | CoolStar | Apache-2.0（`LICENSE.txt`） |
| `drivers/audio/rk3xi2sbus` | CoolStar | Apache-2.0（`LICENSE.txt`） |
| `drivers/audio/codecs/es8323` | CoolStar | Apache-2.0（`LICENSE.txt`） |
| `drivers/audio/csaudiork3x` | Microsoft "Simple Audio Sample"，CoolStar | 该示例是 MS-PL（[Windows-driver-samples](https://github.com/microsoft/Windows-driver-samples)，audio/simpleaudiosample）。CoolStar 的修改没有写明许可证 |
| `drivers/net/dwc_eqos` | Doug Cook | 上游为 MIT（`LICENSE`）；在这里以 GPL-2.0-only 分发（`LICENSING.md`） |
| `drivers/sd/dwcmshc`，以及给 RK3588 打包它的 `drivers/sd/rk3588sdio` | Mario Bălănică，Microsoft 示例 | 上游为 MIT（SPDX 头）；在这里以 GPL-2.0-only 分发（`LICENSING.md`） |
| `drivers/sd/dwcsdhc` | Microsoft sdhc 示例，Greg Garbern，Mario Bălănică | 该示例是 MS-PL（Windows-driver-samples，sd/miniport/sdhc）。worproject 的修改没有写明许可证。它包含本仓库编写的 `rk_emmc_soc.h`、`rk_soc.h` 和 `rk_soc_km.h`，这三个文件为 GPL-2.0-or-later OR MS-PL |
| `drivers/sd/rk_sip_sdmmc_lib` | Mario Bălănică | MIT（SPDX 头） |
| `drivers/lib/arm_smc_lib` | ARM Limited，Microsoft | BSD（文件头） |
| `drivers/shared`、`drivers/include` | Mario Bălănică，Microsoft，NXP，DataCore | MIT / BSD-3-Clause（文件头）；`pl330dma.h` 与 pl330dma 驱动相同。`rk_*.h` 和 `cx_padded.h` 是本仓库编写的，为 GPL-2.0-only，其中 `rk_soc.h` 和 `rk_soc_km.h` 为 GPL-2.0-or-later OR MS-PL |

以下不是来自 worproject。厂商代码是双许可证的，这里注明了所采用的那一项：

| 路径 | 作者 | 许可证 |
|---|---|---|
| `drivers/video/vdpu383/lib/vdpu383_cabac.c` | Rockchip Electronics（MPP） | Apache-2.0 OR MIT（文件头） |
| `drivers/video/vdpu383/lib/vdpu383_h264.c`，寄存器布局 | 移植自 Rockchip MPP，mpp/hal/rkdec | Apache-2.0 OR MIT，按 MIT 使用；整个文件连同这里做的修改为 GPL-2.0-only（文件头） |
| `drivers/video/vdpu383/lib/vdpu383_hevc.c`，寄存器和缓冲区布局 | 移植自 Rockchip MPP，mpp/hal/rkdec/h265d | Apache-2.0 OR MIT，按 MIT 使用；该文件为 GPL-2.0-only（文件头） |
| `drivers/video/vdpu383/lib/vdpu383_hevc_cabac.c`，HEVC CABAC 表 | Rockchip MPP，hal_h265d_com.c | Apache-2.0 OR MIT，按 MIT 使用（文件头） |
| `drivers/video/vdpu383/lib/vdpu381_h264.c`、`vdpu381_hevc.c`，RK3588 解码器的寄存器 | 移植自主线 Linux rkvdec（rkvdec-vdpu381-h264.c、rkvdec-vdpu381-hevc.c、rkvdec-hevc-common.c） | GPL-2.0-only（文件头）。部分寄存器数值参照 MPP 的 hal_h265d_vdpu34x.c，它只有 Apache-2.0，没有复制其中的代码 |
| `drivers/video/vdpu383/lib/vdpu381_vp9.c`，压缩头的读取 | 移植自 Rockchip MPP，mpp/codec/dec/vp9 | Apache-2.0 OR MIT，按 MIT 使用；该文件为 GPL-2.0-only（文件头）。寄存器数值参照 MPP 的 hal_vp9d_vdpu34x.c 和 hal_vp9d_com.c，它们只有 Apache-2.0，没有复制其中的代码 |
| `drivers/video/vdpu383/lib/vdpu383_vp9.c`，寄存器数值和缓冲区处理 | 移植自 Rockchip MPP，mpp/hal/rkdec/vp9d/hal_vp9d_vdpu383.c | Apache-2.0 OR MIT，按 MIT 使用；该文件为 GPL-2.0-only（文件头）。打包函数的位布局参照 MPP 的 hal_vp9d_com.c，它只有 Apache-2.0，没有复制其中的代码 |
| `drivers/video/vdpu383/lib/vdpu383_vp9_probs.c`，VP9 概率表 | 主线 Linux drivers/media/v4l2-core/v4l2-vp9.c，Collabora（数值来自 libvpx） | GPL-2.0（文件头） |
| `drivers/video/vdpu383/lib/vdpu383_av1.c`，寄存器数值、全局记录和缓冲区处理 | 移植自 Rockchip MPP，mpp/hal/rkdec/av1d/hal_av1d_vdpu383.c 和 hal_av1d_com.c，以及 mpp/codec/dec/av1 的推导 | Apache-2.0 OR MIT，按 MIT 使用；该文件为 GPL-2.0-only（文件头） |
| `drivers/video/vdpu383/lib/vdpu383_av1_cdf.c`，默认 CDF 表 | Rockchip MPP，hal_av1d_com.c 的 g_av1d_default_prob | Apache-2.0 OR MIT，按 MIT 使用；该文件为 GPL-2.0-only（文件头） |
| `drivers/video/vdpu383/lib/vpu981_av1.c`、`vpu981_av1_regs.h`、`vpu981_av1_cdf.h`，RK3588 AV1 解码器的寄存器、胶片颗粒和缓冲区处理 | 移植自 mainline Linux drivers/media/platform/verisilicon（rockchip_vpu981_hw_av1_dec.c 等），Collabora | GPL-2.0-only（文件头） |
| `drivers/video/vdpu383/lib/vpu981_av1_cdf.c`，AV1 默认 CDF 表 | mainline Linux rockchip_av1_entropymode.c，Alliance for Open Media | BSD-2-Clause（文件头） |
| `drivers/video/vdpu383/warmup.c`，预热数据和顺序 | Rockchip Electronics，厂商内核 mpp_hack_rk3576.c | GPL-2.0+ OR MIT，按 GPL-2.0 使用；该文件为 GPL-2.0-only（文件头） |
| `drivers/video/rk3xhdmirx/hdmirx_regs.h`，HDMI RX 寄存器布局 | 主线 Linux drivers/media/platform/synopsys/hdmirx/snps_hdmirx.h，Rockchip Electronics | GPL-2.0（文件头） |
| `drivers/video/rk3xhdmirx/hw.c`，采集流程 | 移植自主线 Linux drivers/media/platform/synopsys/hdmirx，Collabora 和 Rockchip Electronics | GPL-2.0（文件头） |
| `drivers/usb/rkusbcpd/udphy.c`，USBDP PHY | 来自 edk2-rk3588 的 UsbDpPhyDxe，移植自 U-Boot 的 phy-rockchip-usbdp.c，Rockchip Electronics，Mario Bălănică | GPL-2.0-or-later，按 GPL-2.0 使用（文件头） |
| `drivers/usb/rkusbcpd/udphy76.c`，RK3576 的 USBDP PHY：初始化序列和寄存器值 | 主线 Linux drivers/phy/rockchip/phy-rockchip-usbdp.c，Rockchip Electronics 和 Collabora | GPL-2.0-or-later，按 GPL-2.0 使用（文件头） |
| `drivers/usb/rkusbcpd/usbpd_dp.h`、`typec_map.h` | edk2-rk3588，与本仓库同一作者 | BSD-2-Clause-Patent（文件头） |
| `drivers/video/rkvenc`，RK3588 编码器的 H.264 和 HEVC 寄存器数值、启动和出错处理顺序 | 基于 "media: rockchip: Add a VEPU580 stateless H.264/HEVC encoder driver for the RK3588"，Arun Iyengar，linux-media，2026-11-10 | GPL-2.0（文件头） |
| `tools/rkvenctest/rfc`，该系列的两个文件，测试用，未改动 | Arun Iyengar | GPL-2.0（文件头） |

`dwcsdhc` 和 `csaudiork3x` 来自 MS-PL 的示例，而 MS-PL 代码不能和 GPL-2.0 代码合并。`es8323` 中也有两个文件（`spb.c`、`spb.h`）带有 Microsoft 示例的版权声明，没有写明许可证。

为本仓库编写的代码为 GPL-2.0-only（见 [LICENSE](LICENSE)）；文件头写明 GPL-2.0-or-later 的按文件头，例如 `tools/rkvencmft`。
放在其他许可证的驱动里的自有文件为 GPL-2.0-or-later OR 该驱动的许可证，驱动按后者使用。
作为特别例外，这些代码的版权人允许把它们与 Microsoft Windows Driver Kit 的静态库（`WificxTLVGenParse.lib`、`TLVGeneratorParser.lib` 等）链接，并分发所得结果。
如果移植来的驱动的许可证允许，该驱动在这里以 GPL-2.0-only 分发：`dwc_eqos` 和 `dwcmshc`，两者上游都是 MIT。
它们的上游声明都保留着，并且各有一个 `LICENSING.md` 说明这一点。

其余的保持各自的许可证，在这里对它们做的修改也按该许可证进行：

- **Apache-2.0 驱动。** Apache-2.0 代码不能和 GPL-2.0-only 代码合并，所以这些驱动及对它们的每处修改都保持 Apache-2.0。`es8323` 中的 `es8388_*.c` 为 GPL-2.0-or-later OR Apache-2.0。
- **共享库和头文件**（`drivers/shared`、`drivers/include`、`drivers/lib`、`rk_sip_sdmmc_lib`）。它们保持宽松许可证，因为
  Apache-2.0 驱动也要用它们来构建。
- **`dwcsdhc` 和 `csaudiork3x`。** 它们保持所来自示例的 MS-PL。`csaudiork3x` 中由本仓库编写的 `dmabuffer.h` 为 GPL-2.0-or-later OR MS-PL。

每个驱动都构建成独立的二进制文件，所以本仓库只是把它们并排分发。

## 参考其他项目的代码

`drivers/net/bcmwlsdio`（BCM43456 Wi-Fi 驱动）是本仓库编写的，采用 GPL-2.0-only。它的芯片和协议文件参照
OpenBSD 的 `bwfm`（Copyright Broadcom Corporation 和 Patrick Wildt，ISC 许可证），其声明保留在 `bwl_regs.h` 中；
并用 Linux brcmfmac（ISC）核对过。见该驱动的 `LICENSING.md`。

`drivers/net/rtw8852be`（RTL8852BE Wi-Fi 驱动）为 GPL-2.0-only。它的 MAC、PHY、射频校准和 PCIe 部分移植自 Linux
`rtw89`（Copyright Realtek Corporation，GPL-2.0 OR BSD-3-Clause），包括寄存器值和固件文件格式；每个文件的文件头都写明了来源。

## 包中在别处构建的部分

驱动包里的这些内容来自其他地方，包中的 `manifest.json` 写明了各自的 commit 或版本。

| 包中的内容 | 来源 | 许可证 |
|---|---|---|
| `wp-dwcmshc`、`wp-rk3xi2sbus`、`wp-csaudiork3x`、`wp-es8323`、`certs/worproject.cer` | worproject 的 v0.2 版本，未改动 | 与上面同名的各行相同 |
| `maliwddm`、`malivop` | [wddm-mali](https://github.com/gahingwoo/wddm-mali) | GPL-2.0；其中的 DLL 包含 Mesa（MIT）。`malicl_arm64.dll` 还包含 LLVM、Clang 和 libclc（Apache-2.0 with LLVM exceptions）、SPIRV-Tools（Apache-2.0）和 SPIRV-LLVM-Translator（NCSA），所以它作为整体按 GPL-3.0-or-later 分发。`OpenCL.dll` 是 Khronos ICD loader（Apache-2.0）。见该仓库的 THIRD_PARTY.md |
| `rknpu`、`rknpu-kmdf`、`rknpumcdm` | [woa-rockchip-npu](https://github.com/gahingwoo/woa-rockchip-npu) | GPL-2.0-only |
| 工具包中的 `RK3576/npu` | woa-rockchip-npu 和 [charsiu](https://github.com/gahingwoo/charsiu) | GPL-2.0-only；Arm optimized-routines，按 MIT 使用；许可证全文在 `RK3576/npu/licenses`。这些程序包含 MinGW-w64 和 LLVM 的运行时（[LICENSES.txt](LICENSES.txt)） |

GPL 部分的源代码在这些仓库中，对应的 commit 由 `manifest.json` 和工具包的 `VERSION.txt` 写明。

WinPE 映像是 Microsoft 的 Windows PE（来自 Windows ADK 加载项，适用 ADK 的许可条款），加入了本仓库的驱动、脚本和工具。
介质上的 `woa-licenses` 里有这些许可证文件。

## 未附带的固件

`drivers/bluetooth/bcm4345bt` 需要 Broadcom 的 BCM4345C5 patchram，它不在本仓库中，也不在本仓库构建的任何包中。
Ampak 为 AP6256 做的版本（armbian/firmware）没有写明许可证；Raspberry Pi 的 BCM43456 版本
（RPi-Distro/bluez-firmware）采用 Cypress 的许可证，允许以目标代码形式再分发，用于 Cypress 的器件。
驱动的 `install-firmware.ps1` 在板子上下载其中之一，固定在某个 commit，并校验其 SHA-256。
为了 BthX 接口参考过 Microsoft 的 SerialHCIBus 示例（MS-PL），但没有使用其中的任何代码，因为 MS-PL 和 GPL-2.0 不能合并。

`drivers/net/rtw8852be` 需要 linux-firmware 中的 `rtw89/rtw8852b_fw-2.bin`（Realtek，LICENCE.rtlwifi-firmware.txt：
允许不加修改地以二进制形式再分发）。它的 `install-firmware.ps1` 在板子上按固定的 commit 下载，并校验 SHA-256。

`drivers/net/bcmwlsdio` 需要 `brcmfmac43456-sdio.bin`、`.txt`（AP6256 的 NVRAM）和 `.clm_blob`。它们也不在本仓库中：
Armbian 的版本没有写明许可证，Raspberry Pi 的版本采用 Synaptics 的二进制许可证（只限目标代码，用于 Synaptics 的芯片）。
它的 `install-firmware.ps1` 在板子上按固定的 commit 下载，并校验 SHA-256；详见 docs/dev/wifi.md。

RK3588 的 GPU 需要 linux-firmware 中的 `mali_csffw.bin`（Arm，`LICENCE.mali-csffw-vpu`：可以整体再分发，须附带许可证副本）。
`install-gpu-firmware.ps1` 按固定的 commit 下载，并校验 SHA-256。

`drivers/bluetooth/rtkbtusb` 需要 linux-firmware 中的 `rtl_bt/rtl8852bu_fw.bin` 及其配置文件，许可证与上面的 Realtek
Wi-Fi 固件相同。它的 `install-firmware.ps1` 会连同许可证全文一起下载。

## 未导入的部分

- worproject 的 `drivers/storage_fix/*.sys` 和 `drivers/usb/usbehci_nointerlocked`：打过补丁的 Microsoft 系统二进制文件
  （`storahci.sys`、`stornvme.sys`、`usbehci.sys`）。修改过的 Windows 二进制文件不能再分发，所以任何包里都没有它们。
  TaishanPi 1M 的 USB 2.0 Type-A 口在 Windows 11 24H2 以下需要 `usbehci_nointerlocked`：
  `tools/woa-deploy/ehci-3rdparty.ps1` 和 `tools/woa-deploy/ehci-3rdparty.sh` 在用户的电脑上从 worproject 的版本下载它。
  `storage_fix` 的 readme 和注册表文件保留下来作参考。
