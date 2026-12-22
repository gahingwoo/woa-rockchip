# rkvenc: RK3588 video encoder, test driver

Work in progress. Encodes single H.264 intra pictures on the first encoder
core (VEPU580) for [rkvencrun](../../../tools/rkvencrun). Apps cannot use
it, and it is not in the release package. The plan is in
[VIDEO-ENCODE.md](../../../docs/VIDEO-ENCODE.md).

## Use

1. In firmware setup, turn on "Video encoder (experimental)". It is off by
   default and exists on the TaishanPi 4M only.
2. Unpack the CI artifact `rkvenc-signed-arm64` on the board. In an
   administrator prompt in that folder (test signing must be on):

       certutil -addstore -f Root signer.cer
       certutil -addstore -f TrustedPublisher signer.cer
       pnputil /add-driver rkvenc.inf /install

3. `rkvencrun info`, `rkvencrun check`, then `rkvencrun encode out.h264`.

To remove it, find its `oem*.inf` with `pnputil /enum-drivers`, run
`pnputil /delete-driver oemNN.inf /uninstall`, and turn the option off.

## If something goes wrong

The driver notes each step in the registry before it takes it, so this also
works after a crash:

    reg query "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP0580\0\Device Parameters"

`LastStep` is the last step begun and `Version` the version register
(0x5060030B expected). After a hang or crash in its start or its first
encode the driver does not touch the hardware again (`NotStarted` is 1, code
10 in Device Manager). To try once more, delete `LastStep` and restart the
device. If Windows still does not start, turn the option off in firmware
setup.

After a failed encode the core is reset. If the reset fails too, `info`
says STOPPED and nothing is encoded until a restart.

## Safety

- Only administrators and SYSTEM can open `\\.\RKVENC`, one handle at a time.
- A caller names buffers by handle. It never gives an address or a register.
- The core runs only behind its IOMMU and reaches four buffers of the
  driver. Without the IOMMU nothing is encoded.

## Sources

- Register values, start and error sequences: "media: rockchip: Add a
  VEPU580 stateless video encoder driver" by Arun Iyengar, GPL-2.0
  ([linux-media, 2026-11-10](https://lore.kernel.org/all/20261110-rkvenc-v1-0-ea8b47122d8c@gmail.com/)).
- IOMMU: mainline Linux `drivers/iommu/rockchip-iommu.c`, GPL-2.0, by way
  of [vdpu383](../vdpu383).
