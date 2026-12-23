# rkvenc: RK3588 video encoder

Experimental. To use it from Windows programs:
[video-encoder.md](../../../docs/video-encoder.md). Encodes H.264 and HEVC I and P pictures on the first encoder core
(VEPU580) for [rkvencmft](../../../tools/rkvencmft) and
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

## Who may use it

Only administrators and SYSTEM, until `UserAccess` is set in the device's
registry key. `encoder.ps1 -On` sets it (`-On -Store`: 2), `-Off` removes it.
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
