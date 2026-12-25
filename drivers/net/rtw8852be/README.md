# rtw8852be: RTL8852BE Wi-Fi

A Windows driver for the Realtek RTL8852BE (Wi-Fi 6, PCIe) on the JLCLab
(LCKFB) TaishanPi 4M's M.2 E-key slot, built in stages. On the board
(Windows 11 IoT 26300, 2026-12-16): the probe, W1 (power on, firmware
download, efuse, MAC init), W2 (interrupt, RX path), W3 (radio up,
passive scan) and W4 (Windows lists networks and connects) pass. Design:
[DESIGN.md](DESIGN.md).

Two drivers from the same sources, install one:

| Package folder | Class | What it does |
|---|---|---|
| `rtw8852be` | System | the bring-up stages (`StopAfter`), results in the registry |
| `rtw8852bewifi` | Net | W4: a Wi-Fi adapter for Windows (`Mode` = `wificx`) |

## Install (Windows 11, test signing on)

From the `rtw8852be-signed-arm64` CI artifact, as administrator:

```
certutil -addstore -f Root signer.cer
certutil -addstore -f TrustedPublisher signer.cer
powershell -ExecutionPolicy Bypass -File install-firmware.ps1
pnputil /add-driver rtw8852be\rtw8852be.inf /install
```

(or `rtw8852bewifi\rtw8852bewifi.inf` for the Wi-Fi adapter, see W4 below)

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
`StopAfter` (`probe`, `W1`, `W2`, `W3`; default `W2`) is how far it goes; `Disable` 1 binds and
touches nothing; `XtalSiRead` 0 skips the probe's one register write;
`DmaAddressBits` 36 uses the 64-bit DMA profile; `FirmwareDir` moves the
firmware folder; `RxBdNum` (16..256, default 64) sizes the RX rings.

## W1: power on, firmware, MAC init

`StopAfter` = `W1`. After the probe it powers the MAC on,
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

## W2: interrupt and RX

The default (`StopAfter` = `W2`). Runs W1 but keeps the MAC on, connects
the INTx line (from W2 on only), and at D0 entry sends one more firmware
command that asks for a done ACK. The answer arrives as a C2H in RXQ: that
checks RX DMA, the interrupt (masked in the ISR, unmasked by the DPC) and
ring handling without the radio. Then interrupts are masked and the MAC
is powered off.

Pass, besides the W1 values:

| Value | Expected |
|---|---|
| `InterruptCreateStatus` | 0 |
| `W2State` | `rx path ok (2 done ACKs)` |
| `C2hDoneAck` | 2 (MAC init's command and the test command) |
| `IsrClaimed`, `RxqPackets` | at least 1, at least 2 |
| `LastC2h` | `cat 1 class 0 func 1 len 12; for H2C class 9 func 20 seq 1 return 0` |
| `W2Irq` | RDU, halt C2H and DMA stuck counts 0 |
| `PowerState` | `off` |

`W2State` `failed: no done ACK` with `IsrClaimed` 0 means the interrupt
never arrived (look at `W2Irq` HISR values); with `RxqPackets` above 0 but
no done ACK, the RX buffers held something else (`W2Rx`).

## W3: radio up, passive scan

`StopAfter` = `W3`. After W2's check it loads the BB, BB gain, both RF
and the NCTL tables from the firmware file, sets Wi-Fi-only coex, runs
RCK, DACK and RX DCK, then listens on each channel (2.4 GHz 1..13, 5 GHz
36..64, 100..144, 149..165, 20 MHz) for `W3DwellMs` and lists the
beacons and probe responses it heard. Nothing is transmitted. The MAC is
powered off at the end. The whole stage takes about 7 s of device start.

Pass, besides the W2 values:

| Value | Expected |
|---|---|
| `W3PhyInitStatus` | 0 |
| `W3Phy` | `BB 1018 writes, gain 66 entries, RF A 948 B 932 writes, RF H2C 294/294 (dropped 0), NCTL 1319 writes (poll ok), ...` |
| `W3Rfk` | `DACK done (timeouts 00)`, `SWSI timeouts 0`, RX DCK 3 runs |
| `W3State` | `scan done: N BSS on 38 channels (M with beacons)` |
| `W3BssCount` | above 0 |
| `W3Bss0`.. | `SSID \| BSSID \| ch \| RSSI dBm \| beacons \| interval`, strongest first; your AP's SSID on its channel |
| `W3Rx` | beacons above 0, `CRC errors` small, `PPDU status` with RSSI above 0 |
| `PowerState` | `off` |

Read the list: `reg query "HKLM\SYSTEM\CurrentControlSet\Enum\PCI\VEN_10EC&DEV_B852&SUBSYS_B85210EC&REV_00" /s /f W3`.

If it fails: `W3Error` names the step (`bb table`, `rf table a`, `coex`,
`nctl`, ...) and the first error. `scan done: no BSS heard` with `W3Rx`
wifi 0 means the radio receives nothing: try `W3RxFilter` 1 (sniffer
mode, no address checks), `W3Channel` with your AP's channel and `W3DwellMs`
1000, and `W3Dack` 0 to rule DACK out. RSSI `? dBm` means no PPDU status
matched (`W3Rx` unmatched/unparsable counts).

W3 knobs (REG_DWORD): `W3DwellMs` (20..2000, default 150), `W3Bands`
(1: 2.4 GHz, 2: 5 GHz, 3: both), `W3Channel` (one channel, 0: all),
`W3Dack` (1), `W3RxDck` (0 off, 1 at init and band change, 2 every
channel), `W3RfH2c` (1: send the RF tables to the firmware, as rtw89),
`W3RxFilter` (raw `R_AX_RX_FLTR_OPT` for the scan, 0: rtw89's scan filter).

## W4a: Windows lists networks

Install `rtw8852bewifi\rtw8852bewifi.inf` (remove the bring-up package
first: `pnputil /enum-drivers`, then `pnputil /delete-driver oemNN.inf
/uninstall` for `rtw8852be.inf`). The device moves to Network adapters as
"Realtek RTL8852BE Wi-Fi 6 (PCIe, WiFiCx)". PrepareHardware runs the probe
and W1, D0 entry W2's check and W3's radio init (no scan); then Windows
drives scans. Each scan listens on 38 channels for `ScanDwellMs` (120 ms,
about 5 s in all) and hands every beacon and probe response to Windows.
Scans are active: after each channel switch the driver sends a wildcard
probe request and one for each SSID Windows asks for (a hidden network's
profile), on DFS channels (52..144) only after a beacon was heard there;
probe responses fill in the names of hidden networks. `ScanActive` = 0
listens only. TX power is one value for every rate (`TxPowerDbm`, default
14) until the firmware's power tables are ported.

Pass: the taskbar's Wi-Fi flyout and `netsh wlan show networks mode=bssid`
list the networks W3 found, with signal and channel. Under
`Device Parameters`:

| Value | Expected |
|---|---|
| `ActiveMode` | `wificx (W4)` |
| `W4State` | `radio ready` |
| `WifiCapsStatus`, `AdapterStartStatus`, `W3PhyInitStatus` | 0 |
| `W4Scan` | `tasks N (done N, aborted 0), last: M BSS indicated ...` with M above 0 |
| `WdiTrace` | the WDI message IDs Windows sent (scan is 4) |

If the adapter does not appear: `W4State` names the step (`failed: W1`,
`failed: RX path`, `failed: phy init`, with `W4Error`); the W1/W2/W3
values above say more. `Mode` = `bringup` (REG_SZ) and disable/enable the
device runs the bring-up stages under this driver instead (`StopAfter`,
default `W3` here). Knobs: `ScanDwellMs` (20..1000), `ScanBands` (1, 2, 3),
and the `W3Dack`, `W3RxDck`, `W3RfH2c` ones above.

Optional TX test (`ScanProbe` = 1, then disable/enable): each scan also
sends one probe request per channel outside 52..144 (no TX on DFS
channels). TX power is not programmed yet, so this only shows whether the
TX path works: `W4Tx` counts the frames sent, their release reports
(`status done` above 0 means the chip took them) and how many BSS answered
with a probe response (above 0 means something reached the air).

## W4b: connect

Connect from the Wi-Fi flyout as usual. The driver takes the BSSIDs
Windows offers for the network in its order (up to 4), and for each: goes
to its channel, waits for its beacon (nothing is sent on a channel before
that, DFS channels included), authenticates (open system), associates
(our RSN element: CCMP, AKM PSK or 802.1X, no PMF; HT 20 MHz; WMM if the
AP has it) and tells the firmware about the link. Windows then runs 802.1X
(PEAP and the like) and the 4-way handshake over the data path; the keys
go into the hardware (CCMP). Data is sent at OFDM 6 Mbps until rate
adaptation is ported (W4c). Hidden networks: the SSID comes from the connect request, and a
directed probe request goes out before authentication. Not yet:
WPA3/SAE, PMF, TKIP, WEP, roaming
between BSSIDs while connected (a scan while connected only listens on
the current channel), power save, 40/80 MHz.

Pass: connected in the flyout, `ipconfig` shows a DHCP address, `ping`
the gateway. Values (Device Parameters):

| Value | Says |
|---|---|
| `W4Link` | `linked 1, connected 1`, the channel, the AKM (0 open, 1 802.1X, 2 PSK), the last join step, auth/assoc tries and the AP's status codes, station H2C errors |
| `W4Join` | the last join: target BSSID and channel, the step, frames and beacons heard on the channel and from which BSSIDs, the target's beacons and probe responses, whether the probe fallback was used |
| `W4Rate` | rate adaptation on, mode, streams, rate mask; ADDBA requests and accepted; BA CAM TIDs |
| `W4RateNow` | the firmware's RA report (the rate in use), TX aggregation state, size, ADDBA tries and status, aggregated frames |
| `W4Rx` | retried and duplicate frames from the AP (many: our ACKs do not reach it), TX drops by cause, the AP's last deauthentication reason |
| `W4EventCount`, `W4Event0`..`7`, `W4EventLast` | kept across device restarts: every link end (WDI reason, AP deauth reason, time since the last beacon), DOT11_RESET, disconnect and radio-off requests, suspend, release and start of the device, each with a UTC time and the data path counters just before |
| `WdiSlowest` | the WDI request that held the worker longest, and the longest TX pump |
| `W4Data` | data frames each way, EAPOL frames each way, keys installed and errors, disconnect reasons |

Reading a failure: `step 'beacon'` no beacon from the target BSSID (the
match is by BSSID only, hidden SSIDs included); when the last scan heard
it, the driver probes for it and takes a probe response instead
(`step 'probe for a silent AP'`, not on a silent DFS channel);
`step 'authentication'` or `'association'` with status 0xFFFF the AP never
answered (TX power, or the frame never left: see `W4Tx`), another status
is the AP's refusal; `EAPOL` counts at 0 in one direction say which way
the handshake broke; key errors point at the security CAM.
`BeaconLossMs` (default 8000) is the link timeout.

## Speed

By default the link is 20 MHz HT, two streams: 144 Mbit/s on the air, about
100 at best for a file. Settings under `Device Parameters` (REG_DWORD),
read when the device starts (disable and enable it):

| Value | Default | With `SpeedUp` = 1 | What it does |
|---|---|---|---|
| `SpeedUp` | 0 | | the defaults of the next five, and a higher priority for the sending thread |
| `RxBdNum` | 64 | 256 | receive buffers |
| `RxReorderMs` | 0 | 100 | received frames in order again; a gap waits this long. 0: off |
| `TxLdpc` | 0 | 1 | LDPC and STBC in both directions |
| `AssocTable` | 0 | 1 | the firmware alone picks the rate of a repeated frame |
| `Edca` | 0 | 1 | the access point's WMM channel access parameters |
| `Iqk` | 0 | 0 | IQ calibration of both paths when joining (`W4Iqk` shows the result) |
| `ChannelWidth` | 20 | 20 | 40 or 80: the access point's width on 5 GHz, up to this. 40 MHz is HT (300 Mbit/s), 80 MHz is VHT (867 Mbit/s) |
| `PhyMode` | 0 | 0 | 1: VHT rates also with a 5 GHz access point that runs VHT at 20 or 40 MHz (173 and 400 Mbit/s). On an 80 MHz access point a narrower link stays HT |
| `CapsWide` | 0 | 0 | 1: Windows is told the widths `ChannelWidth` allows, and of VHT; 0: of 20 MHz HT only, whatever the link runs at |
| `TxPowerDbm` | 14 | 14 | transmit power for every rate |
| `Rfk89` | 0 | 0 | RF calibrations as Linux rtw89 has them, one bit each (table below); read at each join |

`Rfk89` bits. Add them one at a time; `W4Rfk89` shows what ran and what it
found:

| Bit | Calibration | When |
|---|---|---|
| 0x01 | RCK | once after power on |
| 0x02 | DACK | once after power on |
| 0x04 | RX DCK | each join (instead of ours) |
| 0x08 | IQK | each join (instead of ours with `Iqk`) |
| 0x10 | TSSI (transmit power control) | each join |
| 0x20 | DPK (predistortion) | each join |
| 0x40 | DPK tracking by temperature | every 2 seconds while connected |

0x10 and 0x20 bring 0x04 and 0x08 with them. TSSI runs without its
alignment packets, and Bluetooth is not told of a calibration: keep
Bluetooth idle while testing these.

The calibration code in `rtw89/` is Linux rtw89's `rtw8852b_rfk.c` and its
tables (Copyright Realtek Corporation, GPL-2.0 OR BSD-3-Clause), generated
by `tools/rtwregs/rtw89rfk.py`; do not edit it, regenerate it.

Read the result while a copy runs, or up to its last 5 seconds after it:
`W4SpeedRx` (rate, MCS, streams, width, frames per PPDU, retries, gaps),
`W4SpeedTx` (the firmware's rate and retry ratio, the queue, release
statuses) and `W4Speed` (the settings in use, time spent in the DPC).
`W4Rate` has the mode of the link's rate table (6 or 7: HT, 10: VHT) and
its streams. 2.4 GHz stays at 20 MHz; there are no HE rates yet.

