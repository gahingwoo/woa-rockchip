# rkvenc: RK3588 and RK3576 video encoder

Experimental. To use it from Windows programs:
[video-encoder.md](../../../docs/video-encoder.md). Encodes H.264 and HEVC I and P pictures on the first encoder core
for [rkvencmft](../../../tools/rkvencmft) and
[rkvencrun](../../../tools/rkvencrun). In the driver package it is optional
(`install.cmd /online tspi4m /optional`). The design is in
[VIDEO-ENCODE.md](../../../docs/dev/VIDEO-ENCODE.md).

## Use it from the CI artifact

1. In firmware setup, turn on "Video encoder (experimental)". It is off by
   default and exists on the TaishanPi 4M only.
2. Unpack the CI artifact `rkvenc-signed-arm64` on the board. In an
   administrator prompt in that folder (test signing must be on):

       certutil -addstore -f Root signer.cer
       certutil -addstore -f TrustedPublisher signer.cer
       pnputil /add-driver rkvenc.inf /install

3. `rkvencrun info`, `rkvencrun check`, then `rkvencrun encode out.h264`.

To remove it: `encoder.ps1 -Remove`, and turn the option off.

## RK3576

`ACPI\RKCP0510`, the first of its two VEPU510 cores, H.264 only. The
TaishanPi 3M's firmware publishes it by default, that of the CM5-IO and the
ROCK 4D with "Video encoder (experimental)" on.

TaishanPi 3M, Windows 11 23H2: 6277 pictures on 2026-12-24 and about 5100 on
2026-12-26, I and P, 640x360 to 3840x2160, none failed. 1280x720 decodes to
44 dB PSNR. With the drawing of the test pictures 1280x720 runs at 159
pictures a second, 1920x1080 at 42 and 3840x2160 at 11.

`Hold` = 0 (REG_DWORD, `Device Parameters`, read when the device starts)
leaves out Rockchip's hold at the end of a picture. The stream says level 2.1
or higher.

## Who may use it

Every desktop program: the INF sets `UserAccess` 1 in the device's registry
key and registers the H.264 encoder. `encoder.ps1 -Off` sets 0 and takes the
encoder out, `-On -Store` sets 2.
By hand:

    reg add "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP0580\0\Device Parameters" /v UserAccess /t REG_DWORD /d 1 /f

| Value | Who |
|---|---|
| 0 or absent | administrators and SYSTEM |
| 1 | every program |
| 2 | packaged apps and sandboxed processes too |

It takes effect when the device is restarted
(`pnputil /restart-device "ACPI\RKCP0580\0"`).

## If something goes wrong

The driver notes each step in the registry before it takes it, so this also
works after a crash:

    reg query "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP0580\0\Device Parameters"

`LastStep` is the last step begun and `Version` the version register
(0x50603312 on the RK3588). After a hang or crash in its start, its first
encode or its first P picture the driver does not touch the hardware again (`NotStarted` is 1, code
10 in Device Manager). To try once more, delete `LastStep` and restart the
device. If Windows still does not start, turn the option off in firmware
setup.

After a failed encode the core is reset. If the reset fails too, `info`
says STOPPED and nothing is encoded until a restart.

## Safety

- At most eight handles are open at a time. Each is a stream of its own and
  cannot name another's buffers. One may hold 128 MiB, all together 512 MiB.
- A caller names buffers by handle. It never gives an address or a register.
- The core runs only behind its IOMMU and reaches only buffers of the
  driver. Without the IOMMU nothing is encoded.

## Sources

- RK3576: register values traced on a board and field names from the RFC
  above, GPL-2.0; start and end of a picture from Rockchip's kernel,
  `mpp_rkvenc2.c`, GPL-2.0+ OR MIT.
- Register values, start and error sequences: "media: rockchip: Add a
  VEPU580 stateless video encoder driver" by Arun Iyengar, GPL-2.0
  ([linux-media, 2026-11-10](https://lore.kernel.org/all/20261110-rkvenc-v1-0-ea8b47122d8c@gmail.com/)).
- HEVC: patches 4 and 5 of the same series, and its author's correction of
  2026-11-13 in that thread. `tools/rkvenctest` compares both codecs' registers with his
  driver.
- Compared with, for H.264: the driver by Detlev Casanova, Collabora
  ([kernel](https://gitlab.collabora.com/detlev/linux), branch
  `detlev/tyr-dev/rkvenc-variants`;
  [Mesa](https://gitlab.freedesktop.org/detlev.c/mesa), branch
  `detlev/rkvenc`). No code from it.
- HEVC register fields checked against Rockchip's kernel library, GPL-2.0+ OR
  MIT ([copy](https://github.com/ticklab/rockchip-kmpp)).
- IOMMU: mainline Linux `drivers/iommu/rockchip-iommu.c`, GPL-2.0, by way
  of [vdpu383](../vdpu383).
