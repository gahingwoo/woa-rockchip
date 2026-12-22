# Wi-Fi driver for the JLCLab (LCKFB) TaishanPi 3M (BCM43456 over SDIO): design

Status: W1 to W4 are on `main`. bcmwlsdio is board-tested on the
TaishanPi 3M (Windows 10 and 11, 2.4 and 5 GHz) and the CM5-IO (BCM43752,
2.4 GHz); see [wireless](wireless.md). Windows 10 uses the WDI build
([wifi-win10](wifi-win10.md)).

This page is the design: the hardware, the driver model, the stages,
licences and firmware files.

## Contents

- [The hardware](#the-hardware)
- [The choice of driver model](#the-choice-of-driver-model)
- [Architecture](#architecture)
- [SDIO from a Windows function driver](#sdio-from-a-windows-function-driver)
- [Stages](#stages)
- [Registry values (W3)](#registry-values-w3)
- [Licences](#licences)
- [Firmware files](#firmware-files)
- [Tests](#tests)
- [Risks and open questions](#risks-and-open-questions)
- [Other boards](#other-boards)

## The hardware

| | |
|---|---|
| Module | AMPAK AP6256: Broadcom BCM43456 (chip 0x4345 rev 9), FullMAC |
| Bus | SDIO, 4-bit, `sdio: mmc@2a320000`, `rockchip,rk3576-dw-mshc` |
| Controller | Synopsys DesignWare MSHC (**dw_mmc**, not SDHCI). This is the same IP as the SD slot at 0x2a310000, so `drivers/sd/dwcmshc` already drives it |
| Pins | sdmmc1m0: D0..D3 GPIO1 PB4..PB7, CMD PC0, CLK PC1, function 2 |
| Card clock | CRU CLKSEL_CON104 (`cclk_src_sdio`, mux [7:6], div [5:0]), GATE_CON42 bits 11/12, SOFTRST_CON42 bit 12 |
| Interrupt | GIC SPI 252 (GSIV 284). The SDIO card interrupt is RINTSTS/INTMASK bit 24 (Rockchip `sdio_irq = 8`) |
| WL_REG_ON | GPIO1 PC6, active high (`sdio_pwrseq` `reset-gpios`, active low, 200 ms post-power-on delay) |
| HOST_WAKE | GPIO0 PB0, level high (out-of-band interrupt, used later) |
| VBAT | always on. The Q9 switch on GPIO0 PD1 (`vcc_3v3_wl`) is not fitted, see the firmware's `Tspi3mBluetooth.c` |
| 32 kHz LPO | HYM8563 CLKOUT, which the firmware already keeps on for Bluetooth |
| Firmware files | `brcmfmac43456-sdio.bin`, `.clm_blob` and the AP6256 NVRAM `.txt`. None of them can be shipped here; an install script downloads them on the board, as `bcm4345bt` does for its patchram |

Sources: mainline Linux `rk3576.dtsi`, `rk3576-lckfb-tspi-3m.dts`,
`clk-rk3576.c`, `rst-rk3576.c`, `dw_mmc-rockchip.c`, `dw_mmc.c`, and brcmfmac.

## The choice of driver model

Windows has had three Wi-Fi driver models:

| Model | Shape | State on Windows 11 |
|---|---|---|
| Native Wi-Fi (NDIS 6.x 802.11 miniport) | the driver exposes 802.11 OIDs; Windows' Native Wi-Fi does the rest | deprecated since Windows 10; Windows 11 still loads old drivers, but new ones should not use it |
| WDI (WLAN Device Driver Interface) | an NDIS miniport under Microsoft's WDI "upper edge" (wdiwifi.sys). Windows sends TLV-encoded commands and *tasks* (scan, connect, roam), the driver answers with TLV indications | the Windows 10 model; still loads on Windows 11, but Microsoft moved new development to WiFiCx |
| WiFiCx (Wi-Fi class extension) | a NetAdapterCx client (KMDF). The control path is the same WDI command and task set, carried as `WIFIREQUEST` objects; the data path is NetAdapterCx rings | the current model, Windows 11 and later; headers in WDK 26100 (`wificx/`, `dot11wificxintf.h`) |

All of them assume the device firmware does most of the 802.11 work. The
BCM43456 is FullMAC: its firmware scans, authenticates, associates, roams,
and with `sup_wpa=1` also runs the WPA2 4-way handshake. That matches the
WDI task model well: a WDI *scan task* is one `escan`, a *connect task* is
`wsec`/`wpa_auth`/`sup_wpa`/`C_SET_SSID` plus waiting for `E_SET_SSID` and
`E_LINK`. The parts that need thought are where Windows expects to do the
work itself: by default Windows runs its own supplicant (EAPOL frames go
over the data path and the driver installs the keys), and it wants BSS
lists with the raw IEs. Both are available from the firmware (`sup_wpa=0`,
`wsec_key`; escan results carry the IEs).

**Decision.** WiFiCx is the end point (now W4), because it is what Windows 11
drivers are written to, and because it builds on NetAdapterCx, which this
repository already uses for `dwc_eqos`. What the request called "WDI
integration" is done there: WiFiCx carries WDI's commands, so W4 implements
the WDI command and task set, through WiFiCx rather than through a WDI NDIS
miniport.

**No Ethernet-style step.** The plan had one (W5) before WiFiCx; it was
dropped on 2026-11-26 because aic8800usb's WiFiCx 1.0 front end already
existed and fits this core: W4 below goes straight to WiFiCx.

Why not WDI first: it means an NDIS miniport (not KMDF NetAdapter), a TLV
parser and generator, and Microsoft's IHV-only WDI documentation set, all
before a single frame moves. Why not Native Wi-Fi: deprecated, and the work
is not reusable.

## Architecture

```
  Windows Wi-Fi UI, netsh wlan, WlanSvc
  WiFiCx (wificx.sys) / NetAdapterCx                (W4, Stage 3)
  -----------------------------------------------
  bcmwlsdio.sys (KMDF)
    driver.c      PnP, power, bring-up work item, registry breadcrumbs
    sdbus.c       CMD52/CMD53, properties, card interrupt (W4)
    files.c       firmware files from \SystemRoot\System32\drivers\brcm
    -- portable core, no Windows dependency (built for tools/bwltest too) --
    bwl_sdio.c    function 0/1 registers, backplane window, chip RAM, F2 FIFO, clock
    bwl_chip.c    chip ID, EROM scan, ARM CR4 halt/release, RAM size, save/restore
    bwl_bringup.c attach, firmware + NVRAM download, start (HT, F2, mailbox)
    bwl_fw.c      NVRAM conversion, CLM chunks, version strings
    bwl_proto.c   SDPCM frames, BCDC commands and data header, firmware events
    bwl_ctl.c     control channel (polled in W3), iovars, clmload
    bwl_wlan.c    station: escan, join, keys, events, rate and RSSI (W4)
    bwl_data.c    BSS records, elements, 802.11 <-> Ethernet, frame FIFO (W4)
  wificx.cpp, netadapter.c  WDI commands, NetAdapterCx queues (W4)
  -----------------------------------------------
  sdbus.sys   (inbox) SDIO card init, CIS, one PDO per card or function
  sdport.sys  (inbox)
  dwcmshc.sys (ours, W2) RK3576 dw_mmc as the SDIO host, card interrupt
  ACPI \_SB.SDIO  RKCPFE2D, only with "SDIO Wi-Fi (experimental)" on (W1)
```

The portable core is the larger part and the part most likely to have
bugs, so it is kept free of Windows types: the same files compile into the
driver (MSVC, kernel) and into `tools/bwltest` (gcc, Linux), where CI runs
them against a simulated chip. The kernel files are thin.

## SDIO from a Windows function driver

The documented interface is `ntddsd.h`: `SdBusOpenInterface` on the PDO
that sdbus creates for the card, `InitializeInterface` with the callback
for card interrupts, then `SdBusSubmitRequest` (synchronous, below
DISPATCH_LEVEL) or `SdBusSubmitRequestAsync` with an `SDBUS_REQUEST_PACKET`:

- `SDRF_DEVICE_COMMAND` with `SDCMD_IO_RW_DIRECT` (CMD52, response R5) or
  `SDCMD_IO_RW_EXTENDED` (CMD53, with an MDL and a length).
  `SDTT_SINGLE_BLOCK` is byte mode, `SDTT_MULTI_BLOCK_NO_CMD12` block mode.
  The argument word (function, address, block mode, incrementing address,
  count) is built by the driver.
- `SDRF_GET_PROPERTY` / `SDRF_SET_PROPERTY`: `SDP_FUNCTION_NUMBER`,
  `SDP_FUNCTION_BLOCK_LENGTH`, `SDP_BUS_WIDTH`, `SDP_BUS_CLOCK`,
  `SDP_FUNCTION_INT_ENABLE`, and others.

A Broadcom chip needs three functions: F0 (CCCR, FBR, Broadcom's vendor
bytes 0xF0 to 0xF2), F1 (backplane access and the chip's SDIO registers)
and F2 (the frame FIFO). How sdbus maps that onto devices is the main
unknown, and W3 is written to find out rather than assume:

1. **One PDO or one per function.** The W2 board test lists the SD devices.
   The INF binds both IDs seen so far; an instance whose
   `SDP_FUNCTION_NUMBER` is not 1 records itself and stays idle.
2. **Access to other functions.** The driver puts the function number into
   every CMD52/CMD53 argument itself. Whether sdbus passes F0 and F2
   numbers through from F1's PDO decides whether one instance can drive the
   chip. W3 reads the CCCR through F0 first (`Cccr`, `Cmd52Errors`), and
   needs F2 for the version query, so a W3 pass answers both.
3. **IOEx.** The PDO is opened with `SDIO_FLAG_DO_NOT_MANAGE_IO_ENABLE`;
   the driver turns F1 and F2 on itself, F2 only after the firmware runs.
4. **Block size of F2.** For a block-mode CMD53, sdbus programs the host's
   block size from the function's block length, and the F1 PDO's is 64,
   while F2 uses 512. So F2 stays in byte mode (at most 512 bytes per
   command) until the board shows otherwise (`F2BlockMode` = 1). F1 RAM
   writes use block mode with 64-byte blocks, `MaxBlocks` (32) per command.
5. **Interrupts (W4).** The card interrupt comes through dwcmshc (W2 passes
   RINTSTS bit 24 to sdport) to sdbus, which calls the function driver's
   callback with the interrupt masked; the driver clears the cause on the
   chip and calls `AcknowledgeInterrupt`. W3 does not use it and polls.

If 2 fails (sdbus refuses other function numbers), the fallback is to bind
both function PDOs and pass F2 traffic between the two instances through a
private interface. That is more code, not a different design.

## Stages

Each stage is one or two board sessions with a pass/fail reading. Every one
is off by default: the firmware option is off, and the driver's `Stage`
value is 0.

### W3: SDIO access, chip identification, firmware download (code done)

Code: `drivers/net/bcmwlsdio` (KMDF, Class System, no network interface)
and `tools/bwltest`.

What it does, by `Stage`:

| Stage | |
|---|---|
| 0 | open SDBUS, record function number, bus width, clock, block lengths. No card access |
| 1 | + CCCR read; F1 and F2 block sizes; F1 on; ALP clock; chip ID at 0x18000000; EROM core scan; ARM CR4 halted, 802.11 core held in reset; TCM size; KSO; WLAN reset bit; PMU resource reload; F2 off. (bwfm's attach) |
| 2 | + load the three files; NVRAM text converted; firmware to RAM base (0x198000), NVRAM with its length token to the top of RAM, both read back; reset vector to address 0; CPU released; HT clock; mailbox protocol version 4; F2 on and ready; host interrupt mask, watermark 8, save/restore if the chip has it; then over the control channel `C_GET_VERSION`, `cur_etheraddr`, `clmload` + `clmload_status`, `ver`; the firmware console ring |

Acceptance on the board (W3 passes when all hold):

- Stage 0: `SdOpenStatus` 0, `FunctionNumber` 1 on one instance,
  `BusWidth` 4.
- Stage 1: `FwState` = `identified`; `ChipId` 0x4345 (17221), `ChipRev` 9;
  `Cores` lists 800 (chipcommon), 812 (802.11), 829 (SDIO), 83e (ARM CR4)
  among others; `RamSize` non-zero (0xC8000, 819200, is expected but not
  confirmed); `Cmd52Errors` and `Cmd53Errors` 0.
- Stage 2: `FwState` = `running`; `FwVersion` is the firmware's own
  string, e.g. `wl0: ... version 7.45.96 ...`, and `FwVersionNumber`
  matches the file's `FwFileVersion` (7.45.96.0 for the Armbian files);
  `ClmStatus` 0; `MacAddress` set; `FwConsole` has the firmware's start-up
  log.


### W4: the Wi-Fi adapter (WiFiCx 1.0), Stage 3 (code done)

This replaces the earlier W4 to W6 plan (an Ethernet-style adapter first):
Windows 11 23H2 has WiFiCx 1.0, and aic8800usb already had a WiFiCx 1.0
front end (docs/dev/wificx.md on branch `aic8800-wificx`), so bcmwlsdio
uses the same one.

| Stage | |
|---|---|
| 0 to 2 | as above (W3) |
| 3 | + `event_msgs`, `mpc` 0, PM off, `roam_off` 1, infrastructure, optional `Country`, `C_UP`; then a WiFiCx device: escan for scans, `C_SET_SSID` (BSSID and channel) for open and WPA2-PSK/CCMP networks, keys with `wsec_key`, data frames over SDPCM channel 2 (BCDC), firmware events for scan results and link up/down, link rate and RSSI every 5 s |

- Needs `bcmwlwifi.inf` (Class Net), which binds function 1 only
  (`...&FN_1`, as `bcmwlwdi.inf`); functions 2 and 3 stay without a
  driver. Under `bcmwlsdio.inf` Stage 3 runs as 2. Stage is read when the
  device starts.
- `bcmwlwifi.inf` writes Stage 3 on every install (the driver package's
  `bcmwlwifi` folder, Windows 11 builds 22000 to 26099); `bcmwlsdio.inf`
  sets 0 on a new install and keeps an existing value. Both INFs start at
  build 22000: the binary binds WiFiCx, which Windows 10 does not have.
- WPA2: Windows' supplicant by default (`sup_wpa` 0, EAPOL as data frames,
  keys from `SET_ADD_CIPHER_KEYS`). WiFiCx never gives the driver the
  passphrase, so the firmware's supplicant (`sup_wpa` 1, `C_SET_WSEC_PMK`,
  `E_PSK_SUP`, as brcmfmac's FWSUP) is a test path only: `FwSupplicant` 1
  plus `Passphrase` (and optionally `FwSupSsid`) in the registry, reported
  to Windows with the port already authorized. `FwSupCapable` says whether
  the firmware lists `idsup`.
- Polled at PASSIVE_LEVEL by one worker thread (every `PollMs` 2 ms while
  frames move, `IdlePollMs` 10 ms otherwise); nothing at DIRQL. RX
  superframes are switched off (`bus:rxglom` 0) and not taken apart.
- Not in it: hidden networks, WPA3, PMF, TKIP, roaming offload, power
  save, wake on WLAN, `GET_STATISTICS`.


## Registry values (W3)

All under the device's `Device Parameters`
(`HKLM\SYSTEM\CurrentControlSet\Enum\SD\VID_02D0&PID_....\<instance>\Device Parameters`).

Settings (from the INF; the driver reads them at start):

| Value | Default | |
|---|---|---|
| `Stage` | 0 | 0, 1, 2: see above |
| `MaxBlocks` | 32 | 64-byte blocks per block-mode CMD53 on F1 |
| `F2BlockMode` | 0 | 1: allow block mode on F2 |
| `Verify` | 1 | read RAM back after the download |
| `FirmwareDir` | `\SystemRoot\System32\drivers\brcm` | where the three files are |

Written by the driver:

| Value | |
|---|---|
| `LastStep`, `PrevStep`, `StepSeq` | the bring-up step, flushed at each step in stages 0 to 2 (stage 3: lazy flush) |
| `FwState` | `stage 0: ...`, `identified`, `downloaded`, `started`, `running`, or `failed: <step> (<error>)` |
| `LastError`, `ErrorDetail` | the core's error code (-1 I/O, -2 timeout, -3 not the expected chip, -4 bad file or frame, -5 no space, -6 verify, -7 firmware error, -8 state, -9 no credit) and a step-specific word (an address, a register value) |
| `SdOpenStatus`, `FunctionNumber`, `FunctionNumberStatus`, `BusDriverVersion`, `BusWidth`, `BusClock`, `HostBlockLength`, `FunctionBlockLength`, `SetBlockLengthStatus` | what sdbus reports |
| `Cccr` | CCCR bytes 0..3 packed: revision, SD revision, IOEx, IORx; `CccrCaps` byte 8 |
| `ChipIdReg`, `ChipId`, `ChipRev`, `Cores`, `RamBase`, `RamSize`, `PmuRev`, `SrCapable`, `SdioCoreRev` | the chip |
| `FwFileSize`, `NvramFileSize`, `ClmFileSize`, `NvramLength`, `FwFileVersion`, `FileStatus`, `FileMissing` | the files |
| `SharedAddr`, `ConsoleAddr`, `FwConsole` | the firmware's shared block and console log (last 2 KB) |
| `BcdcIoType`, `MacAddress`, `ClmChunks`, `ClmStatus`, `ClmResult`, `FwVersion`, `FwVersionNumber`, `FwCmdStatus` | control channel results |
| `Cmd52Count`, `Cmd53Count`, `Cmd52Errors`, `Cmd53Errors`, `LastSdStatus`, `LastSdArg`, `LastR5Flags` | bus counters |
| `FramesTx`, `FramesRx`, `EventsRx`, `LastEvent`, `RxErrors`, `RxAborts`, `GlomRx`, `MailboxData`, `IntStatus`, `Polls` | frame counters |
| `Cmd53OutsideBounce` | CMD53s refused because their buffer was not inside the bounce buffer (should be 0) |
| `BounceGuardOk` | 1: nothing was written past the bounce buffer during the bring-up |
| `PoolGuardErrors`, `PoolGuardBuffer`, `PoolGuardWhere`, `PoolGuardSize`, `PoolGuardOffset` | a driver buffer written past its end (pool.c); absent if none |

Stage 3 adds (written by the driver): `ActiveMode` (1: Wi-Fi adapter),
`NetClass`, `AddFunction`, `FunctionSource` (0 none, 1 instance ID, 2
hardware IDs, 3 compatible IDs), `WlanInitResult`, `IoType`, `Has5GHz`,
`FwSupCapable`, `WifiInitStatus`, `OsWdiVersion`, `Wifi*CapsStatus`,
`AdapterStartStatus`, `WorkerStartStatus`, `KeyEapolWaitMs` (how long the
last pairwise key waited for message 4 to go out; 200 means it gave up), the `Wdi*` counters and `WdiTrace` as in
aic8800usb's WiFiCx mode, `LinkState` (0 down, 1 joining, 2
associated, 3 keys in), `ConnStatus`, `ConnEvent`, `DisconnectReason`,
`LinkRateKbps`, `LinkRssi`, `RxData`, `RxEapol`, `TxData`, `TxEapol`,
`FwKeys`, `FlowHold`, `NetTx*`, `NetRx*`, `ServiceErrors`. Settings:
`PollMs`, `IdlePollMs`, `ConnectTimeoutMs`, `Country`, `FwSupplicant`,
`Passphrase`, `FwSupSsid`, `WdiVersion`, and two for diagnosis, both off
by default (Windows 10 and 11): `Hs5gLog` (1: keep the join log, read at
every connect, written to `Hs5gData`) and `Hs5gAltMac` (1: use a second,
locally administered address, read when the device starts).

### A network that does not finish joining

As administrator, with Ethernet connected and the network saved in Windows:

```powershell
.\hs5g-log.ps1 -Network <saved network> -Attempts 3 -Out log.txt
.\hs5g-log.ps1 -Off
```

`drivers/net/bcmwlsdio/hs5g-log.ps1` shows each join's events, EAPOL
messages, channel, firmware counters and queue state, and one verdict. The
log has no network name, address, nonce or key. `txchanrej` alone does not
mean a frame was lost: on 5 GHz it also counts the messages of handshakes
that succeed. Look at `rxackucast`.

## BAD_POOL_CALLER at device removal (0xC2/0x99): sdport, fixed by bwlsdflt

Removing any bcmwlsdio device (disable, driver update, uninstall) stopped
Windows with 0xC2, P1 0x99, an address ending in 8. It happens at Stage 0
too, where the driver only opens SDBUS. With the public symbols for
ntoskrnl, Wdf01000 and sdport 22621:

- When the FDO starts, KMDF (`FxPkgFdo::QueryForReenumerationInterface`)
  queries GUID_REENUMERATE_SELF_INTERFACE_STANDARD from the device below it.
  sdport answers (`SdhostPdoGetReenumerationInterface`) with a 0x18-byte
  pool block, tag `SdIc`, as the interface context.
- At IRP_MN_REMOVE_DEVICE, KMDF (`FxPkgFdo::ReleaseReenumerationInterface`)
  calls the interface's dereference. `SdhostReenumerationInterfaceDereference`
  checks the context's signature and then frees `Context - 0x18`.
- That address is never 16-byte aligned, and that is the only check
  `ExFreePoolWithTag` makes before raising 0x99.

Every KMDF function driver on an sdport SDIO function hits this.
`bwlsdflt.sys` (bwlsdflt/) fixes it. It is a WDM lower filter that the INF
puts below the FDO (`LowerFilters`). It completes that one query
unanswered, so KMDF has nothing to release; KMDF uses the interface only
for `WdfDeviceSetFailed(WdfDeviceFailedAttemptRestart)`. The filter cannot
be KMDF: a KMDF filter would make the same query. Each refusal is logged
as `bwlsdflt: refused GUID_REENUMERATE_SELF_INTERFACE_STANDARD`.

Installing the package adds the filter, which means a reinstall, which
means removing the running filterless devices: that removal can still
crash once. Install it offline from the rescue Windows, or with the SDIO
Wi-Fi option off.

To catch a pool writer if anything like this comes back (run elevated,
then restart; the KD listener reports 0xC1/0xC4/0xD6 at the faulting
instruction):

    verifier /flags 0x809 /driver bcmwlsdio.sys sdbus.sys dwcmshc.sys

0x1 special pool, 0x8 pool tracking, 0x800 miscellaneous checks; on
bcmwlsdio.sys this also turns on the KMDF verifier. A second round adds
0x80 (DMA checks) and sdport.sys: `verifier /flags 0x889 /driver
bcmwlsdio.sys sdbus.sys dwcmshc.sys sdport.sys`. sdport.sys also carries
the eMMC boot disk, so keep the rescue Windows at hand; there, undo it
offline by deleting `VerifyDrivers` and `VerifyDriverLevel` under
`HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management`
of the loaded main hive. Online: `verifier /reset`, restart.

Test for the fix: `pnputil /disable-device "<instance>"` on one SD
function device (`SD\VID_02D0&PID_A9BF&FN_n\...`). Without bwlsdflt it
crashed, even at Stage 0. With bwlsdflt it must not crash, and the KD log
shows the refusal at start and `FN<n> teardown: ...` at removal. This
removes only bcmwlsdio's FDO and the filter above sdport's child PDO; the
SD host (dwcmshc, sdport) stays up. A disabled device is not started at the
next boot; `pnputil /enable-device` brings it back.

## Licences

The repository is GPL-2.0-only (`LICENSE`).

| Source | Licence | Use here |
|---|---|---|
| OpenBSD `bwfm` (`sys/dev/ic/bwfm*.{c,h}`, `sys/dev/sdmmc/if_bwfm_sdio.{c,h}`), Broadcom and Patrick Wildt | ISC | code followed closely in `bwl_*.c`; notice kept (`bwl_regs.h`, named in each file). ISC permits this inside a GPL-2.0 work |
| Linux brcmfmac (`drivers/net/wireless/broadcom/brcm80211/brcmfmac`), Broadcom | **ISC**, every file (`SPDX-License-Identifier: ISC`), not GPL | may be used as code as well as a reference; used so far for checks and the RX abort sequence. The Linux kernel APIs it calls are not ported |
| Linux `mmc` core, `dw_mmc` | GPL-2.0 | behaviour only (W2), as before |
| Windows WDK headers and `sdbus.lib` | WDK licence | linked like every driver here |
| Microsoft driver samples (MS-PL) | MS-PL, incompatible with GPL-2.0 | not used |

So the earlier worry, that brcmfmac being in Linux makes it GPL and
reference-only, does not hold: the brcmfmac files are ISC, like bwfm.

## Firmware files

| File | Armbian (default) | Raspberry Pi (option) |
|---|---|---|
| `brcmfmac43456-sdio.bin` | 482 927 bytes, 7.45.96.0 (2017-06-16, AMPAK/Rockchip build `43455c5-roml/43455_sdio-...-ag-...`), SHA-256 `3167956a...2cc67c` | 593 869 bytes, 7.45.96.252 (2026-11-17, with `extsae`), SHA-256 `dc4429f1...c739fb` |
| `brcmfmac43456-sdio.clm_blob` | 7 163 bytes, SHA-256 `2dbd7d22...25e8a` | identical |
| `brcmfmac43456-sdio.txt` (NVRAM) | 2 099 bytes, `AP6256_NVRAM_V1.1_08252017`, SHA-256 `66c71eb5...cfd9e`; used with both | (Pi 400's: different RF board, not used) |
| Source | armbian/firmware `db8cc456`, `brcm/` | RPi-Distro/firmware-nonfree `b1833f18`, `debian/added-firmware/brcm/` |
| Licence | none stated in the repository | Synaptics binary licence (`debian/copyright`): redistribution in object code only, for use with Synaptics chips, no modification |

Linux on this board loads `brcmfmac43456-sdio.bin/.txt/.clm_blob` (no
board-specific `brcmfmac43456-sdio.lckfb,tspi-3m-rk3576.*` exists), the
Armbian files. linux-firmware itself has no 43456 files.

**Not shipped with the driver.** The Armbian files carry no licence, so
they cannot be redistributed. The Raspberry Pi files could be: the Synaptics
licence allows object-code redistribution for use with their chips, and a
firmware file next to a GPL driver is aggregation, not a combined work.
But the licence is a click-through style EULA, "non-transferable", and
forbids modification, so this repository keeps firmware out of it as it
does for Bluetooth. `install-firmware.ps1` downloads the files on the
board, from the pinned commits above, and refuses any file whose SHA-256
differs. CI checks the same hashes and runs the driver's core over the
files (without storing them). A release could still ship the Raspberry Pi
files in a separate archive with their licence text if that is wanted
later; that is a decision for the maintainer, not a technical one.

### CM5-IO (BCM43752)

`install-firmware.ps1 -Chip 43752` fetches, from the same armbian/firmware
commit `db8cc456`:

| File | |
|---|---|
| `brcmfmac43752-sdio.bin` | 743 607 bytes, 18.35.387.23.7 (`<FW-TAG>4362a2-roml/config_sdio_ampak_release_he`, 2020-07-13), SHA-256 `46f62076...f0bdde` |
| `brcmfmac43752-sdio.clm_blob` | 29 225 bytes, SHA-256 `5143146e...a9a97a` (21 `clmload` chunks) |
| `brcmfmac43752-sdio.txt` (NVRAM) | 8 355 bytes, `AP6275S_NVRAM_V1.7_20210726`, SHA-256 `2d272310...6cc66f` |

These are AMPAK's AP6275S files (the chip, BCM43752 rev 2, is the same;
the module and its RF layout are not: the CM5 carries a BW3752-50B1).
They are what brcmfmac ran on this board under Fedora, so they are known to
load; the NVRAM is not tuned for the module. Same licence situation as the
Armbian 43456 files: none stated, so fetched on the board, not shipped.
The firmware's trailer is a `<FW-TAG> ... Version=` line, not the 43456's
`Version: `; `BwlFwImageVersion` reads both. CI runs the driver's core
over the three files against a simulated BCM43752.

### TaishanPi 1M (BCM43430, AP6212)

`install-firmware.ps1 -Chip 43430` fetches, from the same commit, the
files Linux loads on the 1M under Armbian (no `lckfb,tspi-rk3566` file
exists, so the generic names):

| File | |
|---|---|
| `brcmfmac43430-sdio.bin` | 419 798 bytes, 7.45.98.118 (`43430a1-roml`, Cypress, 2021-03-30), SHA-256 `93f3c40c...59f40d` |
| `brcmfmac43430-sdio.clm_blob` | 4 733 bytes, SHA-256 `3376b9c9...2022aa` |
| `brcmfmac43430-sdio.txt` (NVRAM) | 902 bytes, `AP6212_NVRAM_V1.0_20140603`, SHA-256 `f7ab3c14...ae8d99` |
| `BCM43430A1.hcd` (Bluetooth) | 33 376 bytes, `ap6212/bcm43438a1.hcd` ("BCM43438A1 26MHz AP6212A1_CL1"), SHA-256 `d396912a...a5da0` |

The `.bin` and `.clm_blob` are byte for byte linux-firmware's
`cypress/cyfmac43430-sdio.*` (commit `3df9ea0b9bb2`), under
`LICENCE.cypress`: reproduction and distribution in object code, solely
for use with Cypress chips. So unlike the other sets these two could ship
in a package, with that licence text next to them. The NVRAM and the
patchram are AMPAK's with no licence; linux-firmware's
`brcmfmac43430-sdio.AP6212.txt` (GPL-2.0+) has the same values without the
out-of-band wake lines and could replace the NVRAM if shipping is wanted.
For now all four are fetched on the board, as for the other chips.

The NVRAM's `macaddr=00:90:4c:c5:12:38` is AMPAK's placeholder, the same on
every AP6256. Later the driver needs a stable per-board address (for
example derived from the RK3576 OTP CPU ID), set with `cur_etheraddr`
before `C_UP`.

## Tests

`tools/bwltest`, run by CI (`bwltest` job) on Linux with gcc, with
AddressSanitizer and UBSan:

- unit tests: NVRAM conversion (comments, CRLF, blanks, no final newline,
  the token), the image trailer and `ver` version parsers, firmware image
  checks, CLM chunking (flags, lengths), SDPCM build/parse (padding,
  checksum, offsets), TX credit arithmetic with wrap-around, BCDC
  command/reply, the BCDC data header, event parsing;
- the CMD53 split (block/byte, block counts) against the simulated chip;
- a full bring-up against `fakechip.c`: attach (EROM with a 64-bit
  region, a size descriptor, a core without wrappers, a master-wrapper
  CPU), download and verify, CPU release (the simulation refuses a boot
  whose RAM or reset vector or NVRAM token is wrong), start (F2 only after
  the mailbox and the running CPU), the start-up event, version,
  `cur_etheraddr`, the CLM upload (checked byte for byte), `ver`, an
  unknown iovar (error status), the shared block and console;
- faults: a corrupted RAM byte (must fail the verify and not start the CPU),
  an I/O error mid-download, an image larger than RAM;
- the same bring-up with the real Armbian and Raspberry Pi files.

The simulation checks the host side only: command shapes (byte mode within
a block, block mode in whole blocks, no CMD53 on F0, 4-byte lengths, no
crossing the backplane window, F2 only when ready, F2 reads at a fixed
address), ordering, and encodings. It cannot say anything about timing,
about what sdbus allows, or about what the real firmware answers. That is
what the board session is for.

`.github/workflows/ci.yml` also builds the driver with the WDK (`build`
matrix, `wifi`) and makes the test-signed package (`wifi-package`).

## Risks and open questions

1. sdbus and functions 0 and 2 from one PDO (above). Decides one or two
   driver instances.
2. CMD53 sizes through dwcmshc: the largest transfer the miniport accepts
   and whether byte-mode transfers that are not a multiple of 4 ever occur
   (the core never issues them).
3. The SDIO device ID (0xA9BF assumed).
4. The controller clock: W2 starts at 25 or 50 MHz. The firmware download
   (about 480 KB) takes about a second at 25 MHz 4-bit, so this matters
   only for throughput.
5. RAM size and base for rev 9: 0x198000 is bwfm's and brcmfmac's value for
   chip 0x4345; the size is read from the chip.
6. A second start without a power cycle (disable/enable): the stop path
   halts the CPU and turns F1/F2 off, but WL_REG_ON is the firmware's, so
   the chip is not reset. Restart Windows between stages until this is
   tried.
7. WiFiCx documentation and the absence of a public sample (W4).
8. The per-board MAC address (above).

## Other boards

The CM5-IO's BCM43752 is the same Broadcom FullMAC family: `bcmwlsdio`
has its chip entry (`bwl_chip.c`, RAM base 0x170000) and the INF matches
`SD\VID_02D0&PID_AAE8` and `PID_AAE7`. ArmSoM's vendor device tree says
`rtl8852bs`: that is the V1.0 module (BL-M8852BS2), replaced by the
BW3752-50B1 in V1.1.

The ROCK 4D (and the Radxa Dragon Q6A) carry an AICSEMI AIC8800D80 on USB.
Mario Bălănică's `aicwlan` (worproject/dldserv-mirror) is binary only, has
no licence and installs only on 24H2 or later, which the RK3576 cannot
boot. Our own driver for it (WiFiCx on 11, WDI on 10) is on branch
`win10-aic8800-rebased`, not merged.
