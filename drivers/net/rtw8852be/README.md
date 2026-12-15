# rtw8852be: RTL8852BE bring-up

A Windows driver for the Realtek RTL8852BE (Wi-Fi 6, PCIe) on the JLCLab
(LCKFB) TaishanPi 4M's M.2 E-key slot, built in stages that each end in
registry values. The probe (bind, BAR 2, chip cut, DMA rings, firmware
file) passed on the board (Windows 11 22631, 2026-12-15). W1 (power on,
firmware download, efuse, MAC init) is not board-tested. No network
adapter yet. Plan: [DESIGN.md](DESIGN.md).

## Install (Windows 11, test signing on)

From the `rtw8852be-signed-arm64` CI artifact, as administrator:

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
`StopAfter` (`probe`, `W1`, `W2`) is how far it goes; `Disable` 1 binds and
touches nothing; `XtalSiRead` 0 skips the probe's one register write;
`DmaAddressBits` 36 uses the 64-bit DMA profile; `FirmwareDir` moves the
firmware folder; `RxBdNum` (16..256, default 64) sizes the RX rings.

## W1: power on, firmware, MAC init

The default (`StopAfter` = `W1`). After the probe it powers the MAC on,
downloads the firmware over the CH12 ring, reads the efuse, powers off,
then powers on again, downloads again and runs MAC init (DLE/HFC quotas,
DMAC, CMAC, PCIe post-init, one firmware command), then powers off again.
Every wait is bounded; a failure powers the MAC off.

Pass, under `Device Parameters` (with the probe values above):

| Value | Expected |
|---|---|
| `W1State` | `mac init done` |
| `ChipSetupStatus`, `MacInitStatus` | 0 |
| `FwPlan` | `header 144 bytes (sent 80), 3 sections: 311464/13424/2048 bytes` |
| `FwDlTries`, `FwDlStatus` | 1, 7 (firmware ready) |
| `H2cSent` | 331 (165 per download, plus one command) |
| `EfuseSecure` | `FF FF ...` (no secure boot) |
| `EfuseMac` | the card's MAC address (label or Linux `ip link`), not `FF:..` or `00:..` |
| `EfuseAutoload` | 1 |
| `EfuseRfeType` | the RFE type rtw89 logs in Linux (`RFE: n`) |
| `PowerState` | `off` |

On a failure `W1Error` names the step and the first error, `W1Regs` holds
the main registers from just before the power off, and `FwPc` the
firmware program counter if the download failed. `StopAfter` = `probe`
restores the probe-only behaviour.

## W2 (first half): interrupt and RX

`StopAfter` = `W2`. Runs W1 but keeps the MAC on, connects the INTx line
(only at this stage), and at D0 entry sends one more firmware command
that asks for a done ACK. The answer arrives as a C2H in RXQ: that checks
RX DMA, the interrupt (masked in the ISR, unmasked by the DPC) and ring
handling without the radio. Then interrupts are masked and the MAC is
powered off. The channel scan (beacons into a BSS list) needs BB/RF init,
channel setting and RF calibration, which are not ported yet.

Pass, besides the W1 values:

| Value | Expected |
|---|---|
| `InterruptCreateStatus` | 0 |
| `W2State` | `rx path ok (2 done ACKs); radio scan not ported yet` |
| `C2hDoneAck` | 2 (MAC init's command and the test command) |
| `IsrClaimed`, `RxqPackets` | at least 1, at least 2 |
| `LastC2h` | `cat 1 class 0 func 1 len 12; for H2C class 9 func 20 seq 1 return 0` |
| `W2Irq` | RDU, halt C2H and DMA stuck counts 0 |
| `PowerState` | `off` |

`W2State` `failed: no done ACK` with `IsrClaimed` 0 means the interrupt
never arrived (look at `W2Irq` HISR values); with `RxqPackets` above 0 but
no done ACK, the RX buffers held something else (`W2Rx`).
