# rtw8852be: RTL8852BE probe

First step of a Windows driver for the Realtek RTL8852BE (Wi-Fi 6, PCIe)
on the JLCLab (LCKFB) TaishanPi 4M's M.2 E-key slot. It binds
`PCI\VEN_10EC&DEV_B852`, maps BAR 2, reads the chip cut, allocates four
DMA rings, loads and parses the firmware file, and writes what it found to
the registry. No network adapter yet. Plan: [DESIGN.md](DESIGN.md).

Not run on a board yet.

## Install (Windows 11, test signing on)

From the `rtw8852be-probe-signed-arm64` CI artifact, as administrator:

```
certutil -addstore -f Root signer.cer
certutil -addstore -f TrustedPublisher signer.cer
powershell -ExecutionPolicy Bypass -File install-firmware.ps1
pnputil /add-driver rtw8852be\rtw8852be.inf /install
```

`install-firmware.ps1` downloads `rtw8852b_fw-2.bin` and `-1.bin` from
linux-firmware at a pinned commit (or `-Dir` copies them from a folder)
into `C:\Windows\System32\drivers\rtw89`.

Remove: `pnputil /enum-drivers`, then `pnputil /delete-driver oemNN.inf /uninstall`.

## Read the result

```
reg query "HKLM\SYSTEM\CurrentControlSet\Enum\PCI\VEN_10EC&DEV_B852&SUBSYS_B85210EC&REV_00" /s
```

Pass, under `Device Parameters`:

| Value | Expected |
|---|---|
| `ProbeState` | `probed` |
| `PciId`, `PcieLink` | `10EC:B852 ...`, `Gen2 x1` (or Gen1 x1) |
| `Resources`, `InterruptMode` | a memory range of 0x100000, `line (INTx)` (the firmware offers no MSI) |
| `SysCfg1`, `Chip` | not 0xFFFFFFFF; `RTL8852B cut B` or `cut C` |
| `XtalSiStatus` | 0 (then `ChipAcv` is set) |
| `DmaEnablerStatus`, `DmaRingsStatus` | 0 |
| `DmaBelow4G`, `DmaAligned256`, `DmaReadback` | 1 |
| `FwVersion`, `FwElementsMissing` | `0.29.29.19`, 0 |

`SysCfg1` 0xFFFFFFFF means BAR 2 does not answer (link down, card not
powered, or the wrong window mapped): note `Resources` and `PciBars`.
Device Manager shows the device under System devices without a problem code
in every case; the values are the result.

Registry knobs (Device Parameters, then disable and enable the device):
`XtalSiRead` 0 skips the one register write; `DmaAddressBits` 36 uses the
64-bit DMA profile; `FirmwareDir` moves the firmware folder.
