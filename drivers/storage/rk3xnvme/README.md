# rk3xnvme: NVMe where the inbox driver does not work

Storport miniport for NVMe drives, in two packages of the same source:

| Package | Boards | Windows |
|---|---|---|
| `rk3xnvme` | RK3576: ROCK 4D, CM5-IO | 10, build 19041 to 19045 (11 keeps `stornvme.sys`) |
| `../rk3xnvme11` | RK3588: TaishanPi 4M | 11, build 22000 and later |

Board-tested on the CM5-IO before the changes for the RK3588: a 4 GiB file
read back equal.

## Why

The RK3576 PCIe controller does not snoop the CPU caches, so the firmware
declares it `_CCA 0`. For such a device the Windows 10 HAL allocates DMA
common buffers with `PAGE_NOCACHE`, and Windows 10 maps `PAGE_NOCACHE` with
MAIR index 1, a Device memory type. On Device memory every unaligned access
faults, whatever `SCTLR_EL1.A` says. `stornvme.sys` 10.0.19041.1566 copies the
serial number out of its identify buffer with `ldp x8, x9, [x10]` at buffer
+ 4 (`NVMeHwAdapterControl+0x3c8`) and bugchecks 0x7E,
`STATUS_DATATYPE_MISALIGNMENT`. Windows 11 maps `PAGE_NOCACHE` with index 2,
Normal non-cacheable, where unaligned access is allowed.

rk3xnvme keeps its queues, PRP lists and identify buffer in the storport
uncached extension and reads and writes them only with aligned 32 and 64-bit
accesses. Data buffers come from storport's scatter/gather lists.

What it does: one admin and one I/O queue pair (up to 32 commands), the
first active namespace as LUN 0, 512 B to 4 KiB blocks, transfers up to
128 KiB (less if the drive's MDTS says so), flush, line or MSI interrupts plus
a 10 ms poll while commands are outstanding. Not done: more queues,
NVMe pass-through, power states.

A command that times out (30 s) resets the controller. The reset runs in short
steps from the poll timer; new requests wait until it is over, and the
ones the drive held go back to Windows to be sent again. A drive that does not
come back, or that is no longer the same one (serial number, size), gets no
more requests. `tools/nvmetest` runs the driver on Linux against a model of a
controller.

SSD and TRIM: the drive reports VPD page B1 (non-rotating), so Windows
shows it as an SSD and Optimize Drives trims instead of defragmenting. If the
controller has Dataset Management (Identify ONCS bit 2), it also reports VPD
B0 and B2 and LBPME, and SCSI UNMAP becomes one DSM deallocate of up to 256
ranges, one UNMAP at a time.

## RK3588

With an NVMe drive in the PCIe 3.0 slot of the TaishanPi 4M, Windows 11
freezes at the spinner with `stornvme.sys`. Known for other RK3588 boards:
[worproject #6](https://github.com/worproject/Rockchip-Windows-Drivers/issues/6).

What `stornvme.sys` (22621.5697 and 26100.9974) does that does not fit this
SoC: it asks for cached memory for its I/O queues, while the PCIe controller
does not snoop the caches; and its line interrupt routine returns without
touching the controller when it sees no completion, so a level interrupt that
stays active repeats for ever. Which of the two freezes this board is not
measured.

rk3xnvme keeps its queues in uncached memory. After 10 interrupts in a row
without a completion it writes the completion doorbells again, after 20 it
masks the interrupt and polls for 10 ms. The first time each happens it
logs event 11 from `rk3xnvme11` (unique id 0x100 or 0x200).

On this board the installer also disables the `stornvme` service.

Crash dump and hibernation: the driver writes the data back from the CPU
caches itself there. A crash dump from a Windows on the NVMe drive passed on the
TaishanPi 4M (2026-12-24, complete `MEMORY.DMP`). Hibernation has not run on a
board yet: keep it and Fast Startup off (`powercfg /h off`) on a Windows that
runs from NVMe.

What Windows does there (`storport.sys` and `crashdmp.sys` 22621,
`dumpstorport.sys` 19041 and 26100, read with their symbols), and what the
host test runs through: the running copy gets `ScsiStopAdapter`, also on the
hibernation path, and shuts the drive down; a second copy gets
`HwFindAdapter` with a cleared extension, resets the controller, writes the
file and always ends with SYNCHRONIZE CACHE, which becomes a FLUSH; after the
wake, or after a hibernation that was given up, the first copy gets
`ScsiRestartAdapter` and sets everything up again. The driver does not claim
`STOR_FEATURE_DUMP_RESUME_CAPABLE`, so the firmware reads the whole file back.

Board test, TaishanPi 4M, Windows 11 26300, SSSTC CL1-3D128 (2026-12-23):
five restarts with the drive in, 4 GiB written and read back after a restart
with the same SHA-256, ten minutes of four writers with every file compared,
TRIM, chkdsk clean, no storage event. The interrupt guard logged nothing.
Reading was about 396 MiB/s including the hash.

## Write protection

`reg add HKLM\SYSTEM\CurrentControlSet\Services\rk3xnvme11\Parameters\Device /v ReadOnly /t REG_DWORD /d 1`
(or `rk3xnvme`), then restart: the driver refuses every write and TRIM.
Delete the value and restart to write again.

## Boot from NVMe

The service is boot start (`StartType 0`, group `SCSI Miniport`), so Windows
can live on the NVMe drive (ROCK 4D has no eMMC).

`stornvme.inf` matches the same ID, `PCI\CC_010802`. Two things keep it off the
drive, on Windows 10 and on the TaishanPi 4M:

1. The value `stornvme.inf` under `DriverDatabase\DeviceIds\PCI\CC_010802` is
   deleted in the DRIVERS and SYSTEM hives: offline by the package's
   `win10-nvme.cmd W:\` (which `install.cmd W:\` runs; a tool that runs DISM
   itself, such as Maskrom Studio, has to run it after DISM), online by
   `install.cmd /online`'s SYSTEM task. This does not last: a cumulative update
   registers `stornvme.inf` again, and on the TaishanPi 4M it also sets the
   disabled service back to Start 0.
2. Rank, which does last. Windows compares the signature first: a package whose
   certificate is not trusted ranks behind every inbox driver, whatever its ID.
   So `install.cmd` trusts the package's certificates, offline too, and both INFs
   have a better feature score than `stornvme.inf`.

CI installs into Microsoft's own images, adds a cumulative update that replaces
`stornvme`, and looks at what is left. It asks a running Windows for the order
(`tools/nvme-test/rank.ps1`): Windows 11 on Arm for `rk3xnvme11`. For `rk3xnvme`
there is no Windows 10 on Arm to ask, so it is build 20348 with the same INF for
x64. Not covered: a feature update, whose temporary Windows has neither our
driver nor the certificate, and WinRE.

## Test plan (board)

1. CM5-IO, Windows 10 on eMMC with an NVMe drive: `install.cmd /online cm5io`,
   restart. Device Manager: "NVMe controller (Rockchip, Windows 10)" started,
   the disk listed. `reg query "HKLM\SYSTEM\DriverDatabase\DeviceIds\PCI\CC_010802"` (and `HKLM\DRIVERS\...`)
   lists no `stornvme.inf`.
2. Read the MAIR (no driver needed): `reg query
   HKLM\HARDWARE\DESCRIPTION\System\CentralProcessor\0 /v "CP 4510"`. Byte 1
   (bits 15:8) is index 1; Device memory is `0x00` or `0x04`.
3. Data: format the drive NTFS, copy a 4 GiB file there and back, compare
   hashes (`certutil -hashfile`). Repeat after a cold boot.
4. SSD and TRIM: Task Manager shows the disk as SSD;
   `Get-PhysicalDisk | ft FriendlyName,MediaType,BusType` gives SSD, NVMe;
   `fsutil behavior query DisableDeleteNotify` gives 0;
   `Optimize-Volume -DriveLetter X -ReTrim -Verbose` succeeds. Then repeat
   step 3.
5. Load: `diskspd -c2G -b4K -r -o32 -t1 -d60 -w30` and `-b128K -si`; no
   errors in the System log (`Get-WinEvent -LogName System | ? ProviderName -match 'rk3xnvme|disk|storport'`).
6. ROCK 4D, boot from NVMe: apply Windows 10 to the NVMe from WinPE,
   `install.cmd W:\ rock4d`, check it printed the `stornvme.inf` removal,
   boot. Setup's first boot must reach OOBE without 0x7B
   (INACCESSIBLE_BOOT_DEVICE) or 0x7E. Then repeat steps 3 to 5, restart
   and shut down five times each.
7. Sleep state S4 and crash dump: `powercfg /h on`, `shutdown /h` with a file
   copy running, start again, compare the hashes; then a manual crash
   (`CrashOnCtrlScroll` or `NotMyFault`) and look for `C:\Windows\MEMORY.DMP`.
8. Clean shutdown: note "unsafe shutdowns" from `nvme smart-log` in Linux,
   shut Windows down five times, compare: it must not rise.
