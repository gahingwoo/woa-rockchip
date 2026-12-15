# rtw8852be: design note

A Windows 11 ARM64 driver for the Realtek RTL8852BE on the TaishanPi 4M
(RK3588, `pcie2x1l0`, PCIe Gen2 x1, `PCI\VEN_10EC&DEV_B852&SUBSYS_B85210EC`).
Status: the probe passed on the board (2026-12-15). W1 (power on,
firmware download, efuse, MAC init) and the first half of W2 (INTx, RX
rings, C2H) are ported and tested on a simulated chip in CI, not on the
board. Next: BB/RF init from the firmware elements, channel setting and
RF calibration (the radio half of W2), then W3. See [README.md](README.md).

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
