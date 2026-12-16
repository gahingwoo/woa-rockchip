# rtw8852be: design note

A Windows 11 ARM64 driver for the Realtek RTL8852BE on the TaishanPi 4M
(RK3588, `pcie2x1l0`, PCIe Gen2 x1, `PCI\VEN_10EC&DEV_B852&SUBSYS_B85210EC`).
Status (2026-12-16, Windows 11 IoT 26300): the probe, W1 (power on,
firmware download, efuse, MAC init), W2 (INTx, RX rings, C2H) and W3
(BB/RF init from the firmware elements, Wi-Fi-only coex, RCK/DACK/RX DCK,
20 MHz channels, passive scan: 18 BSS on 2.4 and 5 GHz) pass on the board.
W4a (rtw8852bewifi.sys: WiFiCx adapter, Windows-driven passive scans)
passes on the board (19 BSS, 2026-12-16). W4b (connection) is in code,
not board-tested. See
[README.md](README.md).

## Why our own driver

There is no ARM64 Windows driver for this chip (checked 2026-12-15):

- Microsoft Update Catalog, `VEN_10EC&DEV_B852`: every entry sampled (75 of
  75, versions 6001.15.123.334 to 6001.15.165.3, including ones listing
  `pci\ven_10ec&dev_b852&subsys_b85210ec`, e.g. update
  112bc947-9629-436f-9a3f-f0d1f823c744) is `Architecture: AMD64`.
- Driver databases list `netrtwlane601.inf` / `netrtwlane603.inf` for x64
  (and x86) only.
- Snapdragon laptops ship Qualcomm Wi-Fi, so there is no OEM ARM64 Realtek
  PCIe package to borrow; worproject's RK3588 drivers have no Wi-Fi.
- Windows 22631 leaves the card at code 28, so nothing inbox matches there.

x64 kernel drivers do not load on ARM64 Windows (no emulation in kernel mode).

## Architecture

```
  WlanSvc (scan, connect, WPA supplicant), netsh wlan
  WiFiCx 1.0 + NetAdapterCx 2.1          one binary for 22631 and 26xxx
  -------------------------------------------------------------------
  rtw8852be.sys (KMDF)
    front end   WDI commands, capabilities, adapter     reuse bcmwlsdio's
                (wdicore.cpp, wificx.cpp, netadapter.c)  front end
    station     MLME: scan via firmware scan offload, auth/assoc frames,
                deauth/disassoc, beacon loss, BA sessions, RX reorder,
                keys into the security CAM, 802.11 <-> Ethernet
    core        H2C/C2H messages, firmware download, MAC init (DMAC, CMAC,
                DLE and HFC quotas), efuse (MAC address, RFE type, power
                calibration), BB/RF init from firmware elements, channel
                and bandwidth, TX power, RF calibration, Wi-Fi-only coex
    pci         BAR 2, TX rings (ACH0..7, CH12 for H2C/firmware), RX rings
                (RXQ, RPQ), WD pages, INTx ISR/DPC (HIMR/HISR), LTR, ASPM off
  -------------------------------------------------------------------
  pci.sys, ACPI root complex (_CCA 0, INTx only: FADT says MSI not supported)
```

What differs from bcmwlsdio: the BCM43456 is FullMAC (its firmware scans,
joins and even runs WPA). The RTL8852B is a SoftMAC design under Linux's
mac80211: the firmware does rate adaptation, scan offload, beacon filtering
and power save, but the host builds management frames, keeps the
association state, reorders A-MPDU and installs keys. So the driver needs
its own small station MLME. EAPOL goes to Windows' supplicant as data, as in
bcmwlsdio's default path.

Firmware: `rtw8852b_fw-2.bin` (0.29.29.19). Besides the firmware images it
carries, as firmware elements, the BB register table, both radio tables,
NCTL, TX power by rate and limits, TX shape, power tracking and regulatory
data (the probe lists them: `FwElementBitmap`). That replaces rtw89's
23 000-line `rtw8852b_table.c`; only format 2 files are supported.

Data path: NetAdapterCx TX/RX queues. RX buffers and every ring live in
common buffers, which Windows maps uncached for a `_CCA 0` device, so the
CPU never sees stale lines. TX copies each frame into a per-WD bounce area
in a common buffer (simple and coherent; zero-copy TX through the DMA
adapter, which flushes caches, can come later). DMA addresses stay below
4 GiB at first; the chip can do 36 bits.

Interrupts: one level INTx per root complex. The ISR masks HIMR, the DPC
services RX/RPQ/C2H and unmasks, as rtw89's legacy path does.

Windows versions: build against WiFiCx 1.0 and NetAdapterCx 2.1 like
bcmwlsdio, one INF with an `NTARM64.10.0...22000` model for 22631 and
26300 alike. A KMDF client binds a class extension with the same major
version and an equal or higher minor, so a 1.0 client runs on 22631
(registers WiFiCx 1.1, NetAdapterCx 2.1) and on later builds as long as
they keep major 1. Binding 1.2 instead is what kept the aicwlan driver off
22631 (WifiMinimumVersionRequired 2). Before W3 on the board, read
`HKLM\SYSTEM\CurrentControlSet\Control\Wdf\Kmdf\WifiCx\Versions` and
`...\NetAdapterCx\Versions` on 26300. Windows 10 would need the WDI front
end (bcmwlwdi) and attention to Device-memory alignment faults (see
rk3xnvme); not planned.

Reusing bcmwlsdio's front end: wdicore.cpp, wificx.cpp and netadapter.c
call the BCM core (`Bwl*`: firmware scan, join, keys, frame queues). For
this chip that boundary becomes the station MLME above: scan maps to
firmware scan offload plus beacons from RXQ (rtwrx.c's BSS list), connect
to host-built auth/assoc frames. The front end needs a core interface it
does not have yet, so W3 starts with factoring that interface out.

## W3 scope

Ported for RX only: the BB, BB gain, radio A/B and NCTL tables (the
firmware's elements, headline and branch selection as rtw89), the RF
tables sent to the firmware, coex as Wi-Fi only (GNT_WL high, GNT_BT
low), RCK, DACK (with ADDCK, the ADC DC calibration), RX DCK at init and
on band changes, the channel (MAC, BB, RF, LCK check) at 20 MHz, PPDU
status for the RSSI, and the scan RX filter. Left for W4: IQK, TSSI, DPK,
TX power tables, efuse gain offsets (RSSI is a few dB off without them),
DIG and the other trackers, 40/80 MHz.

## W4: WiFiCx

### Stages and their board tests

| Stage | Board test | State |
|---|---|---|
| W4a | Windows lists networks in the Wi-Fi flyout | board PASS 2026-12-16 |
| W4b | connect to an open, WPA2-PSK and WPA2-Enterprise network, DHCP | in code |
| W4c | throughput, WPA3-SAE | in code: firmware rate adaptation, block ack RX, duplicate detection |

W4a as built: a second binary, `rtw8852bewifi.sys` (`rtw8852bewifi.vcxproj`,
`RTW_WIFICX`), from the same sources as the bring-up `rtw8852be.sys`, which
binds no class extension and stays as board-tested. Under its Class Net
INF `Mode` = `wificx` makes it a WiFiCx device; any other `Mode` runs the
bring-up stages. The front end (`rtwwifi.cpp`, `rtwnet.c`) is a copy of
bcmwlsdio's, not shared code: bcmwlsdio is board-tested and its files
carry the Windows 10 WDI variant. Chip lifecycle (`w4.c`): W1 in
PrepareHardware (the MAC address goes into the capabilities), W2's check
and `rtw_phy_init` at D0 entry, MAC off at D0 exit. A scan is a state
machine on the worker thread: one `rtw_set_channel` per channel, the DPC
keeping each BSS's latest body and RSSI in the scan store (`rtwrx.c`,
host-tested), then BSS_ENTRY_LIST and SCAN_COMPLETE. The scan request's
own channel list, SSIDs and dwell are ignored for now.

W4b as built (`rtwsta.c`, `rtwtx.c`, MLME in `rtwwifi.cpp`): the firmware
station as rtw89 sets it up (role maintain, join info, address CAM with
the BSSID CAM part, default CMAC table, port 0 registers), host-built
open authentication and association (RSN element for CCMP with AKM PSK
or 802.1X), EAPOL and data over ACH0 and RXQ, CCMP keys in the security
CAM with the CCMP header built by the driver (the RTL8852B has no
hardware IV generation), deauthentication and beacon loss. Skipped and
why: the association CMAC table and firmware rate adaptation (`ra_info`;
data goes at OFDM 6M with hardware fallback off), TX power tables, IQK,
TSSI and DPK (a short-range link is expected to work without them; range
and rate are W4c), block ack sessions (ADDBA requests are not answered,
so the AP does not aggregate), RX reordering (not needed without
aggregation), PMF and SAE (W4c), off-channel scans while connected.

The original W4b list, for reference: TX WD descriptors and the ACH/CH8 rings with
RPQ release reports (rtw89 `rtw89_core_fill_txdesc`, `pci.c` TX path);
probe requests (active scan, hidden networks); TX power by rate and limits
from the firmware elements; the station role in the firmware (`role_maintain`,
`join_info`, address CAM, CMAC table); host-built authentication and
association; RX data to NetAdapter; keys into the security CAM; firmware
rate adaptation (`ra_info`). IQK and TSSI are expected to be needed for a
usable link; DPK probably not for a first connection.

### The original plan


Windows 11 26H2 (26300) ships WiFiCx 1.2 and later; 22631 has 1.1. One
binary built against WiFiCx 1.0 and NetAdapterCx 2.1 binds both (a client
needs the same major and an equal or lower minor). What W4 needs:

1. **Adapter and WDI front end**: reuse bcmwlsdio's `wificx.cpp`,
   `wdicore.cpp` and `netadapter.c` (WifiDeviceInitConfig,
   capabilities: one station port, 2.4/5 GHz, 20/40/80 MHz, WPA2/WPA3
   ciphers, the MAC address from the efuse). Their `Bwl*` calls become a
   small core interface here: scan, connect, disconnect, keys, TX, RX.
2. **Scan task**: the W3 loop driven by WDI's scan request (channel list,
   dwell, probe requests for active scan, which needs TX), BSS entries
   with IEs reported as WDI scan results. Later: the firmware's scan
   offload (`rtw89_hw_scan_*`).
3. **NetAdapter rings**: RX from RXQ into the NetAdapter RX queue as
   802.11 to Ethernet (LLC/SNAP strip); TX from the TX queue into ACH0..3
   with TX WD pages and RPQ release reports; management frames on CH8.
4. **Connection**: host-built auth (open, SAE for WPA3) and association
   frames, a station MLME for the state, the firmware role, MAC ID, CMAC
   table and address CAM (`rtw89_fw_h2c_role_maintain`, `join_info`,
   `cam`), BA sessions and RX reordering, beacon loss and deauth handling.
5. **Security**: WPA2-PSK first. The 4-way handshake runs in Windows'
   supplicant: EAPOL frames pass as data, the PTK/GTK come back through
   WDI and go into the security CAM (`rtw89_fw_h2c_sec_cam`); the chip
   does CCMP/GCMP in hardware. WPA3-SAE: the commit/confirm exchange runs
   in Windows too (WDI SAE indications), the driver only carries the auth
   frames. Nothing runs in the firmware's own supplicant.
6. **TX side of the radio**: TX power by rate and limits from the
   elements, TSSI, IQK and DPK, as rtw89's `rfk_channel`.

## Port or rewrite

Linux rtw89 is `GPL-2.0 OR BSD-3-Clause` (Realtek); this repository is
GPL-2.0-only, so its code can be carried with the notice kept. Port: register
maps, power on/off sequences, MAC init, firmware download and H2C/C2H
formats, efuse parsing, PHY and RF calibration (`rtw8852b.c`,
`rtw8852b_common.c`, `rtw8852b_rfk.c`, `mac.c`, `phy.c`, `fw.c`, parts of
`pci.c`), as plain C with no Windows types (testable on the host, as
bcmwlsdio's core is). Rewrite: the Linux plumbing (mac80211, cfg80211, skb,
NAPI, workqueues, locking), the MLME, the data path onto NetAdapter, coex
beyond Wi-Fi-only.

Firmware licence (`LICENCE.rtlwifi-firmware.txt`): binary redistribution
without modification is allowed with the notice; no reverse engineering;
its patent grant covers only use with an OSI-licensed OS, so it does not
extend to Windows. Following the repository's rule the files are not
committed; `install-firmware.ps1` fetches them at a pinned commit.

## Effort (one developer, weeks)

| Component | Weeks |
|---|---|
| Probe (this branch): bind, BAR, DMA rings, firmware parse | done |
| MAC power on/off, MAC init, DLE/HFC quotas | 2 to 3 |
| Firmware download over CH12, H2C/C2H channel | 1 to 2 |
| PCI data path: TX/RX rings, WD pages, RPQ, INTx ISR/DPC | 3 to 4 |
| Efuse, BB/RF init from elements, channel/bandwidth, TX power | 3 to 4 |
| RF calibration (IQK, DPK, TSSI, DACK, RCK, RX DCK, thermal) | 3 to 5 |
| Station MLME, scan offload, keys, RX reorder, rate reports | 4 to 6 |
| WiFiCx front end (reuse bcmwlsdio) | 2 to 3 |
| Wi-Fi-only coex, regulatory | 1 to 2 |
| Power save (LPS, D3), ASPM | 2 (later) |
| Board testing, stability | 3 to 4 |
| **Total** | **24 to 35** |

A first connection (open and WPA2-PSK, 20/40/80 MHz, no power save, no
Bluetooth coex) is the first 16 to 20 weeks of that.

## Risks, highest first

1. **RF calibration and BB init.** IQK/DPK/TSSI mistakes give a radio that
   works badly rather than not at all (low rate, short range). Mitigation:
   the board also runs Linux; capture rtw89's register writes there and diff.
2. **Non-coherent DMA.** Any buffer the chip writes and the CPU reads
   through a cached mapping goes stale. Mitigation: rings and RX buffers in
   common buffers only, TX bounced, no assumption of coherency; the probe
   already reports `DmaReadback` and ring addresses.
3. **INTx only.** No MSI on this firmware; a level interrupt per root
   complex must be masked in the ISR or it storms. rtw89 supports legacy
   interrupts, so the sequence exists.
4. **SoftMAC under WDI.** WiFiCx expects connect and roam as tasks; the
   MLME has to give it exact status and timing (association, disconnect
   reasons, PMKID). Scope: station mode only.
5. **PCIe power management on RK3588.** rtw89 has quirks for ASPM L1/L1ss;
   start with ASPM and LPS off.
6. **Firmware coupling.** H2C formats change between firmware versions;
   pin 0.29.29.19 and check `FwVersion` before starting.
7. **Bluetooth.** The combo's BT is on USB; with BT in use, coex beyond
   Wi-Fi-only is needed (rtw89 `coex.c` is large).
