# NVMe drives

English | [简体中文](nvme.zh-CN.md)

| Board | Use |
|---|---|
| ROCK 4D | Windows is installed on it and starts from it |
| ArmSoM CM5-IO | as a data drive |
| TaishanPi 4M | as a data drive, with driver package 0.9.0 or later. Windows can start from it too |
| Other RK3588 boards | [Windows can be installed on it](install-rk3588.md) |

## TaishanPi 4M

Windows' own NVMe driver freezes this board at the start. So the order
matters:

1. Without the drive in the slot, [install the driver package](update.md)
   (0.9.0 or later) and restart.
2. Shut down, disconnect power, put the drive in, start.
3. A new drive has to be set up once in Disk Management.

Windows 24H2 has started from an NVMe drive here; the
[installer for RK3588 boards](install-rk3588.md) can put it there. Keep hibernation off, it is not tested with NVMe:
`powercfg /h off`. Take a data drive out before a large Windows update; the
update may start without our driver.

A Windows update brings Windows' own NVMe driver (`stornvme`) back and turns
it on. Nothing to do: the drive stays on our driver. Tested with KB5127648 on
Windows 24H2, on an NVMe system drive.

**Windows freezes with the spinning circle:** take the drive out, or in the
firmware setup set *PCI Express 3.0 > Support State* to Disabled. Then do the
steps above.

As a data drive tested on Windows 26H2 with one drive (SSSTC CL1-3D128): 4 GB
read back equal, ten minutes of writing without an error, about 400 MB/s reading.
